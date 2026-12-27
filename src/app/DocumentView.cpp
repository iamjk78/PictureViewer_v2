#include "app/DocumentView.hpp"

#ifdef Q_OS_MACOS
#include "app/QuickLookView.hpp"
#include "app/WebPreviewView.hpp"
#endif
#include "core/CloudFile.hpp"
#include "core/ImageFormats.hpp"
#include "core/MailMessage.hpp"
#include "core/TextDocument.hpp"

#include "core/SafeImage.hpp"
#include <QVBoxLayout>
#include <QPushButton>
#include <QLabel>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHeaderView>
#include <QImage>
#include <QImageReader>
#include <QRegularExpression>
#include <QScrollBar>
#include <QTableWidget>
#include <QTextDocument>
#include <QTimer>
#include <QtConcurrent>

namespace pictureviewer {

namespace {

// Víc textu by QTextDocument sázel citelně dlouho; na posouzení souboru stačí.
constexpr qint64 kMaxTextBytes = 1024 * 1024;
constexpr qint64 kMaxMailBytes = 30 * 1024 * 1024;
constexpr int kMaxCsvRows = 2000;
constexpr int kMaxCsvColumns = 100;
// HTML se sází řádově pomaleji než prostý text (tabulky 1 MB = několik sekund).
constexpr qsizetype kMaxHtmlChars = 200 * 1024;
constexpr qsizetype kMaxMarkdownChars = 300 * 1024;
constexpr qint64 kMaxHtmlBytes = 5 * 1024 * 1024;   // než se vyhodí skripty a styly
constexpr int kMaxImages = 20;
constexpr int kMaxTableDepth = 8;
constexpr int kMaxImageSide = 1600;
constexpr qint64 kMaxImagePixels = 40 * 1000 * 1000;
constexpr qint64 kImmediateBytes = 64 * 1024;       // menší soubory bez prodlevy
constexpr int kDelayMs = 250;

// Upraví HTML cizího původu tak, aby šlo rychle vysázet.
QString preparedHtml(const QString &html)
{
    QString result = textdoc::stripScriptsAndStyles(html);
    // Vložený obrázek by sám vyčerpal limit a text za ním by se neukázal.
    static const QRegularExpression largeData(QStringLiteral("data:[^\"'\\s>)]{20000,}+"),
                                              QRegularExpression::CaseInsensitiveOption);
    result.remove(largeData);
    // Zkrátit dřív, než se text dál zpracovává.
    const bool truncated = result.size() > kMaxHtmlChars;
    if (truncated) {
        result.truncate(kMaxHtmlChars);
        // Rozříznutá značka by spolkla i upozornění na zkrácení.
        const qsizetype open = result.lastIndexOf(u'<');
        if (open > result.lastIndexOf(u'>')) {
            result.truncate(open);
        }
    }
    result = textdoc::limitTableNesting(result, kMaxTableDepth);
    if (truncated) {
        result += QStringLiteral("<p><i>%1</i></p>")
                      .arg(DocumentView::tr("[Zobrazen jen začátek souboru]"));
    }
    return result;
}

// Hlavičky a seznam příloh nad textem zprávy. Vše z hlaviček je cizí text —
// vkládá se výhradně escapovaný.
QString mailHtml(const mail::MailMessage &message)
{
    auto row = [](const QString &label, const QString &value) {
        return value.isEmpty() ? QString()
                               : QStringLiteral("<p style=\"margin:0\"><b>%1:</b> %2</p>")
                                     .arg(label, value.toHtmlEscaped());
    };
    QString html = QStringLiteral("<h3>%1</h3>").arg(message.subject.toHtmlEscaped());
    html += row(DocumentView::tr("Od"), message.from);
    html += row(DocumentView::tr("Komu"), message.to);
    html += row(DocumentView::tr("Kopie"), message.cc);
    html += row(DocumentView::tr("Datum"), message.date);

    QStringList attachments;
    for (const mail::Attachment &attachment : message.attachments) {
        attachments << QStringLiteral("%1 (%2 kB)")
                           .arg(attachment.name, QString::number((attachment.size + 1023) / 1024));
    }
    html += row(DocumentView::tr("Přílohy"), attachments.join(QStringLiteral(", ")));
    html += QStringLiteral("<hr>");

    if (!message.htmlBody.isEmpty()) {
        html += message.htmlBody;
    } else if (message.rtfOnly) {
        html += DocumentView::tr("<p><i>Text této zprávy je uložený jen ve formátu RTF "
                                 "a nelze ho zobrazit.</i></p>");
    } else {
        html += QStringLiteral("<div style=\"white-space:pre-wrap\">%1</div>")
                    .arg(textdoc::wrapLongLines(message.plainBody).toHtmlEscaped());
    }
    return html;
}

} // namespace

SafeTextBrowser::SafeTextBrowser(QWidget *parent)
    : QTextBrowser(parent)
{
    setOpenLinks(false);
    setOpenExternalLinks(false);
}

QVariant SafeTextBrowser::loadResource(int type, const QUrl &name)
{
    // Prázdná, ale PLATNÁ odpověď: na neplatnou by si Qt zdroj zkusilo načíst
    // samo (a tím i ze sítě / UNC cesty, což na Windows prozradí přihlašovací údaje).
    QImage blocked(1, 1, QImage::Format_ARGB32);
    blocked.fill(Qt::transparent);

    if (type != QTextDocument::ImageResource) {
        return QByteArray("");
    }
    if (m_baseDirectory.isEmpty() || !(name.isRelative() || name.isLocalFile())) {
        return blocked;
    }

    const QString requested = name.isLocalFile() ? name.toLocalFile() : name.path();
    // Absolutní a UNC cesty se odmítnou ještě před jakýmkoli dotazem na disk.
    if (requested.isEmpty() || QDir::isAbsolutePath(requested)
        || requested.startsWith(u'\\') || !name.host().isEmpty()) {
        return blocked;
    }
    const QString root = QDir::cleanPath(m_baseDirectory) + u'/';
    const QString path = QDir::cleanPath(root + requested);
    if (!path.startsWith(root)) {
        return blocked;
    }
    if (!QFileInfo(path).isFile() || isCloudOnly(path) || ++m_imagesLoaded > kMaxImages) {
        return blocked;
    }
    QBuffer buffer;
    QImageReader reader;
    setImageSource(reader, buffer, path);
    const QSize size = reader.size();
    // Dekóduje se na UI vlákně — obří obrázky by zamrazily okno.
    const qint64 pixels = static_cast<qint64>(size.width()) * size.height();
    if (pixels > kMaxImagePixels || m_pixelsLoaded + qMax<qint64>(0, pixels) > 2 * kMaxImagePixels) {
        return blocked;
    }
    m_pixelsLoaded += qMax<qint64>(0, pixels);
    if (size.width() > kMaxImageSide || size.height() > kMaxImageSide) {
        reader.setScaledSize(size.scaled(kMaxImageSide, kMaxImageSide, Qt::KeepAspectRatio));
    }
    const QImage image = reader.read();
    return image.isNull() ? blocked : image;
}

DocumentView::DocumentView(QWidget *parent)
    : QStackedWidget(parent)
    , m_text(new SafeTextBrowser(this))
    , m_table(new QTableWidget(this))
{
    // Bez fokusu — šipky a klávesové zkratky patří hlavnímu oknu (procházení,
    // mazání, přesun), stejně jako u obrázků.
    m_text->setFocusPolicy(Qt::NoFocus);
    m_table->setFocusPolicy(Qt::NoFocus);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);

    m_prompt = new QWidget(this);
    m_prompt->setBackgroundRole(QPalette::Base);   // stejné pozadí jako hlášení
    m_prompt->setAutoFillBackground(true);
    m_promptText = new QLabel(m_prompt);
    m_promptText->setTextFormat(Qt::RichText);
    m_promptText->setAlignment(Qt::AlignCenter);
    m_promptText->setWordWrap(true);
    m_promptButton = new QPushButton(m_prompt);
    m_promptButton->setFocusPolicy(Qt::NoFocus);
    connect(m_promptButton, &QPushButton::clicked, this, &DocumentView::promptAccepted);
    auto *promptLayout = new QVBoxLayout(m_prompt);
    promptLayout->addStretch();
    promptLayout->addWidget(m_promptText);
    promptLayout->addWidget(m_promptButton, 0, Qt::AlignHCenter);
    promptLayout->addStretch();

    addWidget(m_text);
    addWidget(m_table);
    addWidget(m_prompt);

    m_delay = new QTimer(this);
    m_delay->setSingleShot(true);
    m_delay->setInterval(kDelayMs);
    connect(m_delay, &QTimer::timeout, this, [this] {
        const QString path = std::exchange(m_pendingPath, {});
        if (path.isEmpty()) {
            return;
        }
        // Čtení ze sítě a rozbor velké zprávy nesmí držet okno.
        m_readCancel = makeCancelFlag();
        auto *watcher = new QFutureWatcher<Content>(this);
        connect(watcher, &QFutureWatcher<Content>::finished, this,
                [this, watcher, path, token = m_token] {
            watcher->deleteLater();
            // Mezitím se zobrazilo něco jiného (clear() posouvá token).
            if (token == m_token && !present(path, watcher->result())) {
                showMessage(tr("<p>Soubor se nepodařilo otevřít.</p>"));
            }
        });
        watcher->setFuture(QtConcurrent::run(
            ioPool(), [path, cancel = m_readCancel] { return read(path, *cancel); }));
    });
}

bool DocumentView::loadFile(const QString &path)
{
    clear();

    const QFileInfo requested(path);
    if (!requested.isReadable()) {
        return false;
    }
#ifdef Q_OS_MACOS
    const QString extension = requested.suffix().toLower();
    if ((extension == QLatin1String("htm") || extension == QLatin1String("html"))
        && WebPreviewView::isAvailable()) {
        showWebPage(path);
        return true;
    }
#endif
    if (requested.size() <= kImmediateBytes) {
        return render(path);
    }
    m_text->setPlainText(tr("Načítám…"));
    m_pendingPath = path;
    m_delay->start();
    return true;
}

bool DocumentView::render(const QString &path)
{
    const std::atomic<bool> never{false};
    return present(path, read(path, never));
}

// static — běží i na pracovním vlákně, na widgety nesahá.
DocumentView::Content DocumentView::read(const QString &path, const std::atomic<bool> &cancelled)
{
    Content content;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return content;
    }
    content.ok = true;
    const QString suffix = QFileInfo(path).suffix().toLower();
    const bool isMail = isMailFile(QStringLiteral(".") + suffix);
    // E-mail se musí přečíst celý (přílohy a struktura jsou až za textem).
    if (isMail && file.size() > kMaxMailBytes) {
        content.tooLarge = true;
        return content;
    }
    const bool isHtml = suffix == QLatin1String("htm") || suffix == QLatin1String("html");
    const qint64 size = file.size();
    file.close();
    std::optional<QByteArray> data = readUnlessCancelled(
        path, isMail ? kMaxMailBytes : isHtml ? kMaxHtmlBytes : kMaxTextBytes, cancelled);
    if (!data) {
        content.ok = false;
        return content;
    }
    content.data = std::move(*data);
    content.truncated = size > content.data.size();

    if (isMail) {
        const std::optional<mail::MailMessage> message = suffix == QLatin1String("msg")
                                                             ? mail::parseMsg(content.data)
                                                             : mail::parseEml(content.data);
        content.data.clear();
        content.mail = true;
        if (message) {
            content.mailBody = preparedHtml(mailHtml(*message));
        }
    }
    return content;
}

bool DocumentView::present(const QString &path, const Content &content)
{
    clear();
    if (!content.ok) {
        return false;
    }
    if (content.tooLarge) {
        showMessage(tr("<p>Zpráva je pro náhled příliš velká.</p>"));
        return true;
    }
    if (content.mail) {
        if (content.mailBody.isEmpty()) {
            showMessage(tr("<p>Soubor není čitelná e-mailová zpráva.</p>"));
        } else {
            // Bez základní složky: zpráva nesmí načíst žádný soubor z disku.
            m_text->setHtml(content.mailBody);
        }
        return true;
    }
    const QFileInfo info(path);
    const QString suffix = info.suffix().toLower();
    const bool isHtml = suffix == QLatin1String("htm") || suffix == QLatin1String("html");
    const QByteArray &data = content.data;
    bool truncated = content.truncated;

    QString text = isHtml ? textdoc::decodeHtml(data) : textdoc::decodeText(data);
    const QString notice = tr("[Zobrazen jen začátek souboru]");

    if (suffix == QLatin1String("csv")) {
        text.replace(QLatin1String("\r\n"), QLatin1String("\n")).replace(u'\r', u'\n');
        const QList<QStringList> rows =
            textdoc::parseCsv(text, textdoc::detectCsvDelimiter(text), kMaxCsvRows + 1);
        const bool moreRows = rows.size() > kMaxCsvRows;
        const int rowCount = static_cast<int>(qMin<qsizetype>(rows.size(), kMaxCsvRows));
        int columnCount = 0;
        for (const QStringList &row : rows) {
            columnCount = qMax(columnCount, static_cast<int>(row.size()));
        }
        const bool moreColumns = columnCount > kMaxCsvColumns;
        columnCount = qMin(columnCount, kMaxCsvColumns);

        m_table->setRowCount(rowCount);
        m_table->setColumnCount(columnCount);
        for (int r = 0; r < rowCount; ++r) {
            const QStringList &row = rows.at(r);
            for (int c = 0; c < qMin(columnCount, static_cast<int>(row.size())); ++c) {
                m_table->setItem(r, c, new QTableWidgetItem(row.at(c)));
            }
        }
        if (truncated || moreRows || moreColumns) {
            m_table->insertRow(m_table->rowCount());
            m_table->setItem(m_table->rowCount() - 1, 0, new QTableWidgetItem(
                truncated || moreRows ? notice : tr("[Další sloupce nejsou zobrazeny]")));
        }
        setCurrentWidget(m_table);
        return true;
    }

    if (suffix == QLatin1String("json")) {
        text = textdoc::indentJson(text, kMaxTextBytes);
        truncated = truncated || text.size() >= kMaxTextBytes;
    }
    if (truncated) {
        text += QLatin1String("\n\n") + notice;
    }
    m_text->setBaseDirectory(info.absolutePath());
    if (suffix == QLatin1String("md")) {
        if (text.size() > kMaxMarkdownChars) {
            text.truncate(kMaxMarkdownChars);
            text += QLatin1String("\n\n") + notice;
        }
        const QString wrapped = textdoc::wrapLongLines(text);
        if (textdoc::hasHugeMarkdownTable(wrapped)) {
            m_text->setPlainText(tr("[Tabulka je příliš velká, zobrazen zdrojový text]") + u"\n\n"
                                 + wrapped);
        } else {
            m_text->setMarkdown(textdoc::limitMarkdownHtml(wrapped, kMaxTableDepth));
        }
    } else if (isHtml) {
        m_text->setHtml(preparedHtml(text));
    } else {
        m_text->setPlainText(textdoc::wrapLongLines(text));
    }
    return true;
}

#ifdef Q_OS_MACOS
void DocumentView::showSystemPreview(const QString &path)
{
    clear();
    if (m_quickLook == nullptr) {
        m_quickLook = new QuickLookView(this);
        addWidget(m_quickLook);
    }
    setCurrentWidget(m_quickLook);
    m_quickLook->setFile(path);
}
#endif

#ifdef Q_OS_MACOS
void DocumentView::showWebPage(const QString &path)
{
    clear();
    if (m_web == nullptr) {
        m_web = new WebPreviewView(this);
        addWidget(m_web);
        connect(m_web, &WebPreviewView::scrollRefused, this, &DocumentView::scrolledPastEnd);
        // Náhradní zobrazení, kdyby WebKit selhal.
        connect(m_web, &WebPreviewView::failed, this, [this](const QString &failedPath) {
            if (!render(failedPath)) {
                showMessage(tr("<p>Soubor se nepodařilo otevřít.</p>"));
            }
        });
    }

    setCurrentWidget(m_web);
    // WebKit by soubor bez uvedeného kódování četl špatně — dostane UTF-8 kopii.
    auto toUtf8 = [](const std::optional<QByteArray> &data) {
        return data && !textdoc::declaresCharset(*data) ? textdoc::decodeText(*data).toUtf8()
                                                        : QByteArray();
    };
    const qint64 size = QFileInfo(path).size();
    m_readCancel = makeCancelFlag();
    if (size > kMaxHtmlBytes) {
        m_web->setFile(path, {});
    } else if (size <= kImmediateBytes) {
        m_web->setFile(path, toUtf8(readUnlessCancelled(path, size, *m_readCancel)));
    } else {
        auto *watcher = new QFutureWatcher<QByteArray>(this);
        connect(watcher, &QFutureWatcher<QByteArray>::finished, this,
                [this, watcher, path, token = m_token] {
            watcher->deleteLater();
            if (token == m_token) {
                m_web->setFile(path, watcher->result());
            }
        });
        watcher->setFuture(QtConcurrent::run(ioPool(), [path, size, toUtf8, cancel = m_readCancel] {
            return toUtf8(readUnlessCancelled(path, size, *cancel));
        }));
    }
}
#endif

void DocumentView::showMessage(const QString &html)
{
    clear();
    m_text->setHtml(html);
}

void DocumentView::showPrompt(const QString &html, const QString &buttonText)
{
    clear();
    m_promptText->setText(html);
    m_promptButton->setText(buttonText);
    setCurrentWidget(m_prompt);
}

void DocumentView::clear()
{
    ++m_token;
    if (m_readCancel) {
        *m_readCancel = true;
    }
    m_delay->stop();
    m_pendingPath.clear();
#ifdef Q_OS_MACOS
    if (m_quickLook != nullptr) {
        m_quickLook->clear();
    }
    if (m_web != nullptr) {
        m_web->clear();
    }
#endif
    m_text->setBaseDirectory({});
    // clear() zahodí i zdroje a formátování předchozího dokumentu.
    m_text->clear();
    m_text->document()->setDefaultStyleSheet({});
    m_table->clear();
    m_table->setRowCount(0);
    m_table->setColumnCount(0);
    setCurrentWidget(m_text);
}

bool DocumentView::scrollPage(bool forward)
{
#ifdef Q_OS_MACOS
    if (m_web != nullptr && currentWidget() == m_web) {
        m_web->scrollPage(forward);
        return true;
    }
#endif
#ifdef Q_OS_MACOS
    // Quick Look polohu neprozradí — raději zůstat u dokumentu.
    if (m_quickLook != nullptr && currentWidget() == m_quickLook) {
        return true;
    }
#endif
    QScrollBar *bar = currentWidget() == m_table ? m_table->verticalScrollBar()
                                                 : m_text->verticalScrollBar();
    if (forward ? bar->value() >= bar->maximum() : bar->value() <= bar->minimum()) {
        return false;
    }
    bar->triggerAction(forward ? QAbstractSlider::SliderPageStepAdd
                               : QAbstractSlider::SliderPageStepSub);
    return true;
}

} // namespace pictureviewer
