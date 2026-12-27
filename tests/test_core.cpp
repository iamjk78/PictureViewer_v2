#include <QElapsedTimer>
#include <QtTest>

#ifdef Q_OS_MACOS
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <QBuffer>
#include <QDir>
#include <QImageReader>
#include <QFile>
#include <QSettings>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QtEndian>

#include "ExifTestData.hpp"
#include "app/CategoryManager.hpp"
#include "app/DocumentView.hpp"
#include "app/OfficeConverter.hpp"
#include "app/ImageLoader.hpp"
#include "app/ProfileManager.hpp"
#include "app/ScreenCapture.hpp"
#include "app/SettingsManager.hpp"
#include "app/SlideshowController.hpp"
#include "app/ThumbnailCacheManager.hpp"
#include "app/UpdateChecker.hpp"
#include "app/FileRetry.hpp"
#include "core/SafeImage.hpp"
#include "core/DisplayName.hpp"
#include "core/BulkDirectoryLister.hpp"
#include "core/CompanionFinder.hpp"
#include "core/ContentState.hpp"
#include "core/ImageResize.hpp"
#include "core/DiagLog.hpp"
#include "core/ExifThumbnail.hpp"
#include "core/ImageMetadataReader.hpp"
#include "core/ImageSaveFormat.hpp"
#include "core/FileNaming.hpp"
#include "core/FileStampIndex.hpp"
#include "core/FolderNavigator.hpp"
#include "core/ImageCatalog.hpp"
#include "core/ImageFormats.hpp"
#include "core/TextDocument.hpp"
#include "core/MailMessage.hpp"

using namespace pictureviewer;
using namespace exiftest;

namespace {

// Vytvoří prázdný soubor dané velikosti (v bajtech) na dané cestě.
// Minimální OLE Compound File se zprávou: sektory 512 B, všechny proudy v
// mini proudu, položky složky spojené jen přes "pravého sourozence".
QByteArray makeMsg()
{
    struct Item { QString name; int type; int parent; QByteArray data; };
    auto utf16 = [](const QString &s) {
        return QByteArray(reinterpret_cast<const char *>(s.utf16()), s.size() * 2);
    };
    auto le32 = [](QByteArray &b, qsizetype at, quint32 v) { qToLittleEndian(v, b.data() + at); };

    QByteArray properties(32 + 16, '\0');
    le32(properties, 32, 0x00390040);
    qToLittleEndian<quint64>((1700000000ULL + 11644473600ULL) * 10000000ULL, properties.data() + 40);

    const QList<Item> items = {
        {"Root Entry", 5, -1, {}},
        {"__properties_version1.0", 2, 0, properties},
        {"__substg1.0_0037001F", 2, 0, utf16(QStringLiteral("Žádost o dovolenou"))},
        {"__substg1.0_0C1A001F", 2, 0, utf16("Jan Novak")},
        {"__substg1.0_5D01001F", 2, 0, utf16("jan@example.com")},
        {"__substg1.0_1000001F", 2, 0, utf16(QString(200, u'x') + " konec")},
        {"__attach_version1.0_#00000000", 1, 0, {}},
        {"__substg1.0_3707001F", 2, 6, utf16("smlouva.pdf")},
        {"__substg1.0_37010102", 2, 6, QByteArray(100, 'p')},
    };

    QByteArray miniStream;
    QList<quint32> miniFat;
    QByteArray directory(((items.size() + 3) / 4) * 512, '\0');
    for (int i = 0; i < items.size(); ++i) {
        const Item &item = items.at(i);
        const qsizetype at = i * 128;
        const QByteArray name = utf16(item.name);
        directory.replace(at, name.size(), name);
        qToLittleEndian<quint16>(name.size() + 2, directory.data() + at + 64);
        directory[at + 66] = char(item.type);
        quint32 sibling = 0xFFFFFFFF;
        quint32 child = 0xFFFFFFFF;
        for (int j = items.size() - 1; j >= 0; --j) {
            if (j > i && items.at(j).parent == item.parent) { sibling = j; }
            if (items.at(j).parent == i) { child = j; }
        }
        le32(directory, at + 68, 0xFFFFFFFF);
        le32(directory, at + 72, sibling);
        le32(directory, at + 76, child);
        le32(directory, at + 116, item.data.isEmpty() ? 0xFFFFFFFE : miniFat.size());
        le32(directory, at + 120, item.data.size());
        const int sectors = (item.data.size() + 63) / 64;
        for (int s = 0; s < sectors; ++s) {
            miniFat.append(s + 1 < sectors ? miniFat.size() + 1 : 0xFFFFFFFE);
        }
        miniStream += item.data + QByteArray(sectors * 64 - item.data.size(), '\0');
    }

    // Rozložení: 0 FAT, 1 miniFAT, pak adresář a mini proud.
    const int directorySectors = directory.size() / 512;
    const int miniSectors = (miniStream.size() + 511) / 512;
    miniStream += QByteArray(miniSectors * 512 - miniStream.size(), '\0');
    QByteArray fat(512, '\xFF');
    le32(fat, 0, 0xFFFFFFFD);
    le32(fat, 4, 0xFFFFFFFE);
    auto link = [&](int first, int count) {
        for (int s = first; s < first + count; ++s) {
            le32(fat, s * 4, s + 1 < first + count ? s + 1 : 0xFFFFFFFE);
        }
    };
    link(2, directorySectors);
    link(2 + directorySectors, miniSectors);
    le32(directory, 116, 2 + directorySectors);   // kořen = mini proud
    le32(directory, 120, miniStream.size());

    QByteArray miniTable(512, '\xFF');
    for (int i = 0; i < miniFat.size(); ++i) {
        le32(miniTable, i * 4, miniFat.at(i));
    }

    QByteArray header(512, '\0');
    header.replace(0, 8, QByteArray("\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8));
    qToLittleEndian<quint16>(9, header.data() + 30);
    qToLittleEndian<quint16>(6, header.data() + 32);
    le32(header, 44, 1);
    le32(header, 48, 2);
    le32(header, 56, 4096);
    le32(header, 60, 1);
    le32(header, 64, 1);
    le32(header, 68, 0xFFFFFFFE);
    for (int i = 0; i < 109; ++i) {
        le32(header, 76 + i * 4, i == 0 ? 0 : 0xFFFFFFFF);
    }
    return header + fat + miniTable + directory + miniStream;
}

bool writeFileOfSize(const QString &path, qint64 bytes)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    if (bytes > 0) {
        file.seek(bytes - 1);
        file.write("\0", 1);
    }
    file.close();
    return true;
}

// Jedinečné jméno aplikace → vlastní INI soubor SettingsManageru.
void settingsManagerSetup()
{
    qApp->setApplicationName(QStringLiteral("PictureViewerTest"));
    qApp->setOrganizationName(QStringLiteral("PictureViewerTestOrg"));
}

} // namespace

class TestCore : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        // Nastavení / cache / profily se zapisují do testovacího umístění, ne do
        // skutečných uživatelských složek.
        QStandardPaths::setTestModeEnabled(true);
    }

    // ── ImageFormats ─────────────────────────────────────────────────────────
    void imageFormats_commonExtensionsSupported()
    {
        // JPEG a PNG jsou v každém rozumném Qt buildu.
        QVERIFY(isSupportedImageExtension(".jpg"));
        QVERIFY(isSupportedImageExtension(".png"));
    }

    void imageFormats_caseInsensitive()
    {
        QVERIFY(isSupportedImageExtension(".JPG"));
        QVERIFY(isSupportedImageExtension(".PnG"));
    }

    void imageFormats_unknownRejected()
    {
        QVERIFY(!isSupportedImageExtension(".xyz"));
        QVERIFY(!isSupportedImageExtension(".txt"));
    }

    // ── Dokumenty ────────────────────────────────────────────────────────────
    void documents_listedOnlyWhenEnabledAndNeverPaired()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        for (const char *name : {"a.docx", "a.jpg", "a.txt", "b.xlsx", "c.HTML"}) {
            QVERIFY(writeFileOfSize(dir.filePath(QString::fromLatin1(name)), 1));
        }
        QCOMPARE(ImageCatalog().loadFolder(dir.path()).size(), 1);
        QCOMPARE(ImageCatalog({".docx", ".txt", ".xlsx", ".html"}).loadFolder(dir.path()).size(), 5);
        QCOMPARE(ImageCatalog({".docx"}).loadFolder(dir.path()).size(), 2);

        // Každá podporovaná přípona patří právě do jednoho přepínatelného typu.
        QStringList listed;
        for (const DocumentType &type : documentTypes()) {
            listed += type.extensions;
        }
        QStringList supported = supportedTextExtensions() + supportedOfficeExtensions();
        listed.sort();
        supported.sort();
        QCOMPARE(listed, supported);

        // Smazání/přesun dokumentu nesmí vzít stejnojmennou fotku a naopak.
        const CompanionIndex index = CompanionIndex::build(listAllFiles(dir.path()));
        for (const char *name : {"a.docx", "a.jpg", "a.txt"}) {
            const QString path = dir.filePath(QString::fromLatin1(name));
            QVERIFY(CompanionFinder::findCompanions(path).isEmpty());
            QVERIFY(index.companionsOf(path).isEmpty());
        }
    }

    void textDocument_decodesUtf8AndCp1250()
    {
        const QString czech = QStringLiteral("Příliš žluťoučký kůň");
        QCOMPARE(textdoc::decodeText(czech.toUtf8()), czech);
        QVERIFY(textdoc::declaresCharset("<head><META charset=\"windows-1250\">"));

        // Hluboko vnořené tabulky se rozloží, mělké zůstanou; </table> v atributu
        // ani v komentáři počítadlo neoklame.
        const QString nested = QStringLiteral("<table><tr><td title='</table>'><!--</table>-->").repeated(20)
                               + QStringLiteral("x") + QStringLiteral("</td></tr></table>").repeated(20);
        const QString limited = textdoc::limitTableNesting(nested, 8);
        QCOMPARE(limited.count(QStringLiteral("<table>")), 8);
        QVERIFY(limited.contains(u'x'));
        const QString flat = QStringLiteral("<table><tr><td>a</td></tr></table>");
        QCOMPARE(textdoc::limitTableNesting(flat, 8), flat);
        QVERIFY(textdoc::declaresCharset(
            "<meta http-equiv=Content-Type content='text/html; charset=utf-8'>"));
        QVERIFY(textdoc::declaresCharset("\xEF\xBB\xBF<p>x</p>"));
        QVERIFY(!textdoc::declaresCharset("<meta name=viewport><p>charset=utf-8</p>"));
        QCOMPARE(textdoc::decodeText(QByteArray("\x9Elu\x9Dou\xE8k\xFD")),
                 QStringLiteral("žluťoučký"));
    }

    void textDocument_htmlUsesDeclaredCharset()
    {
        const QByteArray latin2("<meta charset=iso-8859-2><p>\xB9\xBB\xBE</p>");
        QVERIFY(textdoc::decodeHtml(latin2).contains(QStringLiteral("<p>šťž</p>")));
        QCOMPARE(textdoc::decodeHtml("<meta charset=\"utf-16\">\x9E"),
                 QStringLiteral("<meta charset=\"utf-16\">ž"));
        QCOMPARE(textdoc::decodeHtml("\x9E"), QStringLiteral("ž"));
        // Platné UTF-8 má přednost před chybnou deklarací.
        QVERIFY(textdoc::decodeHtml("<meta charset=iso-8859-2>\xC5\xA1").endsWith(u'š'));
    }

    void textDocument_markdownKeepsCodeAndAddresses()
    {
        auto limited = [](const QString &text) { return textdoc::limitMarkdownHtml(text, 8); };
        const QString inlineCode = QStringLiteral("Komentář `<!--` začíná takto.\n\nKonec.");
        QCOMPARE(limited(inlineCode), inlineCode);
        const QString fence = QStringLiteral("```html\n<!-- x -->\n<b>y</b>\n```\nza\n");
        QCOMPARE(limited(fence), fence);
        // Mnoho „značek“ v kódu: žádná se nesmí ztratit.
        const QString templates = QStringLiteral("```\n") + QStringLiteral("vector<int> v;\n").repeated(100)
                                  + QStringLiteral("```\n");
        QCOMPARE(limited(templates).count(QStringLiteral("int> v;")), 100);
        const QString people = QStringLiteral("* <jan@example.com>\n").repeated(100);
        QCOMPARE(limited(people).count(QStringLiteral("jan@example.com")), 100);
        QVERIFY(limited(QStringLiteral("a <!-- b\n\nkonec")).contains(QStringLiteral("konec")));
        // Mimo kód omezení platí dál a kód ho nesmí obejít (uvnitř HTML bloku
        // ``` blok kódu nezačíná).
        QCOMPARE(limited(QStringLiteral("<ul>").repeated(1000)).count(QStringLiteral("<ul>")), 40);
        QVERIFY(limited(QStringLiteral("<div>\n```\n") + QStringLiteral("<ul>").repeated(1000))
                    .count(QStringLiteral("<ul>")) <= 40);
        QVERIFY(!limited(QStringLiteral("<div>\n```\n") + QStringLiteral("<table><tr><td>").repeated(20))
                     .contains(QStringLiteral("<table>")));
        QElapsedTimer timer;
        timer.start();
        limited(QStringLiteral("<b>") + QStringLiteral("` `` ``` ").repeated(30000));
        limited(QStringLiteral("<!-- -->") + QStringLiteral("a.").repeated(100000));
        QVERIFY(timer.elapsed() < 3000);
    }

    void textDocument_indentsJsonWithoutChangingContent()
    {
        const QString json = QStringLiteral("{\"b\":1.50,\"a\":[\"x, {y}\\\"\",{}],\"c\":[]}");
        QCOMPARE(textdoc::indentJson(json, 1000),
                 QStringLiteral("{\n  \"b\": 1.50,\n  \"a\": [\n    \"x, {y}\\\"\",\n    {}\n  ],\n  \"c\": []\n}"));
        QVERIFY(textdoc::indentJson(QString(100000, u'['), 5000).size() < 6000);
    }

    void textDocument_stripsScriptsAndStyles()
    {
        QCOMPARE(textdoc::stripScriptsAndStyles(
                     "<head><STYLE type=x>a<b{}</style></head><p>x</p><script>1<2</SCRIPT>y"),
                 QStringLiteral("<head></head><p>x</p>y"));
        QCOMPARE(textdoc::stripScriptsAndStyles("a<style>nedokončený"), QStringLiteral("a"));
    }

    // ── E-maily ──────────────────────────────────────────────────────────────
    void mail_parsesMimeMessage()
    {
        const QByteArray eml =
            "From: =?utf-8?B?SmFuIE5vdsOhaw==?= <jan@example.com>\r\n"
            "To: petr@example.com\r\n"
            "Subject: =?iso-8859-2?Q?P=F8=EDli=B9?=\r\n =?iso-8859-2?Q?_=BElu=BB?=\r\n"
            "MIME-Version: 1.0\r\n"
            "Content-Type: multipart/mixed; boundary=\"AA\"\r\n\r\n"
            "--AA\r\nContent-Type: multipart/alternative; boundary=BB\r\n\r\n"
            "--BB\r\nContent-Type: text/plain; charset=utf-8\r\n"
            "Content-Transfer-Encoding: quoted-printable\r\n\r\nAhoj k=C5=AF=\r\nni\r\n"
            "--BB\r\nContent-Type: text/html; charset=utf-8\r\n\r\n<p>Ahoj</p>\r\n--BB--\r\n"
            "--AA\r\nContent-Type: application/pdf\r\n"
            "Content-Disposition: attachment; filename*=utf-8''%C5%A1.pdf\r\n"
            "Content-Transfer-Encoding: base64\r\n\r\naGVsbG8=\r\n--AA--\r\n";
        const auto message = mail::parseEml(eml);
        QVERIFY(message.has_value());
        QCOMPARE(message->from, QStringLiteral("Jan Novák <jan@example.com>"));
        QCOMPARE(message->subject, QStringLiteral("Příliš žluť"));
        QCOMPARE(message->plainBody, QStringLiteral("Ahoj kůni"));
        QCOMPARE(message->htmlBody, QStringLiteral("<p>Ahoj</p>"));
        QCOMPARE(message->attachments.size(), 1);
        QCOMPARE(message->attachments.first().name, QStringLiteral("š.pdf"));
        QCOMPARE(message->attachments.first().size, 5);
        QVERIFY(!mail::parseEml("jen nějaký text").has_value());
    }

    void mail_keepsTextAroundInlineAttachments()
    {
        auto mixed = [](const QByteArray &parts) {
            return *mail::parseEml("Subject: x\nContent-Type: multipart/mixed; boundary=A\n\n" + parts
                                   + "--A--\n");
        };
        const QByteArray body = "--A\nContent-Type: text/plain\n\nprvni\n";
        const QByteArray pdf = "--A\nContent-Type: application/pdf; name=a.pdf\n\nx\n";

        auto message = mixed(body + "--A\nContent-Type: text/html\nContent-Disposition: inline; "
                                    "filename=report.html\n\n<p>r</p>\n");
        QCOMPARE(message.plainBody, QStringLiteral("prvni"));
        QVERIFY(message.htmlBody.isEmpty());
        QCOMPARE(message.attachments.size(), 1);
        QCOMPARE(message.attachments.first().name, QStringLiteral("report.html"));

        message = mixed(body + pdf + "--A\nContent-Type: text/plain\n\ndruhy\n");
        QCOMPARE(message.plainBody, QStringLiteral("prvni\ndruhy"));
        QCOMPARE(message.attachments.size(), 1);

        // Apple Mail: HTML verze rozdělená přílohou uvnitř multipart/alternative.
        message = mixed("--A\nContent-Type: multipart/alternative; boundary=B\n\n"
                        "--B\nContent-Type: text/plain\n\nprosty\n"
                        "--B\nContent-Type: multipart/mixed; boundary=C\n\n"
                        "--C\nContent-Type: text/html\n\n<p>1</p>\n"
                        "--C\nContent-Type: text/html\n\n<p>2</p>\n--C--\n--B--\n");
        QCOMPARE(message.plainBody, QStringLiteral("prosty"));
        QCOMPARE(message.htmlBody, QStringLiteral("<p>1</p><p>2</p>"));

        // Jediný text má název: pořád je to zpráva.
        message = mixed("--A\nContent-Type: text/plain; name=text.txt\n\najo\n");
        QCOMPARE(message.plainBody, QStringLiteral("ajo"));

        // „=“ bez platného kódu zůstane.
        message = mixed("--A\nContent-Type: text/plain\nContent-Transfer-Encoding: quoted-printable\n\n"
                        "x?a=b&c=dz=3D\n");
        QCOMPARE(message.plainBody, QStringLiteral("x?a=b&c=dz="));
    }

    void mail_parsesOutlookMessage()
    {
        const auto message = mail::parseMsg(makeMsg());
        QVERIFY(message.has_value());
        QCOMPARE(message->subject, QStringLiteral("Žádost o dovolenou"));
        QCOMPARE(message->from, QStringLiteral("Jan Novak <jan@example.com>"));
        QVERIFY(message->plainBody.endsWith(QStringLiteral("konec")));
        QVERIFY(message->date.contains(QStringLiteral("2023")));
        QCOMPARE(message->attachments.size(), 1);
        QCOMPARE(message->attachments.first().name, QStringLiteral("smlouva.pdf"));
        QCOMPARE(message->attachments.first().size, 100);
    }

    // Poškozený nebo podvržený soubor nesmí shodit aplikaci ani ji zacyklit.
    void mail_survivesDamagedInput()
    {
        const QByteArray good = makeMsg();
        for (qsizetype length = 0; length < good.size(); length += 97) {
            mail::parseMsg(good.left(length));
        }
        for (qsizetype at = 8; at + 4 <= good.size(); at += 4) {
            for (const char *value : {"\x00\x00\x00\x00", "\xFF\xFF\xFF\x7F"}) {
                QByteArray broken = good;
                broken.replace(at, 4, QByteArray(value, 4));
                mail::parseMsg(broken);
            }
        }
        mail::parseEml("Subject: x\nContent-Type: multipart/mixed; boundary=A\n\n--A");
        mail::parseEml("Subject: x\n" + QByteArray("Content-Type: multipart/mixed; boundary=A\n\n--A\n")
                                            .repeated(500));
    }

    void textDocument_parsesCsv()
    {
        const QString text = QStringLiteral("a;\"b;\"\"x\"\"\";c\r\n1;\"dva\nřádky\";3\n");
        const QChar delimiter = textdoc::detectCsvDelimiter(text);
        QCOMPARE(delimiter, QChar(u';'));
        const QList<QStringList> rows = textdoc::parseCsv(text, delimiter, 10);
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows.at(0), (QStringList{"a", "b;\"x\"", "c"}));
        QCOMPARE(rows.at(1).at(1), QStringLiteral("dva\nřádky"));
        QCOMPARE(textdoc::parseCsv(text, delimiter, 1).size(), 1);
        QCOMPARE(textdoc::detectCsvDelimiter("Vypis z uctu\nDatum;Castka\n1.1.;1234,50\n"), QChar(u';'));
        QCOMPARE(textdoc::detectCsvDelimiter("jen\njeden\nsloupec\n"), QChar(u','));
    }

    void imageFormats_pdfDetection()
    {
        QVERIFY(isPdfFile(".pdf"));
        QVERIFY(isPdfFile(".PDF"));
        QVERIFY(!isPdfFile(".jpg"));
        QVERIFY(isSupportedDocumentExtension(".pdf"));
    }

    void imageFormats_combinedFileCheck()
    {
        QVERIFY(isSupportedFileExtension(".jpg"));
        QVERIFY(isSupportedFileExtension(".pdf"));
        QVERIFY(!isSupportedFileExtension(".exe"));
    }

    // ── ImageCatalog: přirozené řazení ───────────────────────────────────────
    void catalog_naturalSort()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        // Záměrně vytvořeno v "lexikograficky matoucím" pořadí.
        const QStringList names = {
            "img10.jpg", "img2.jpg", "img1.jpg", "img20.jpg", "img3.jpg"
        };
        for (const QString &name : names) {
            QVERIFY(writeFileOfSize(dir.filePath(name), 1));
        }

        ImageCatalog catalog;
        const QStringList result = catalog.loadFolder(dir.path(), true);

        QStringList fileNames;
        for (const QString &path : result) {
            fileNames.append(QFileInfo(path).fileName());
        }

        const QStringList expected = {
            "img1.jpg", "img2.jpg", "img3.jpg", "img10.jpg", "img20.jpg"
        };
        QCOMPARE(fileNames, expected);
    }

    void catalog_sortByNameDescending()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        for (const QString &name : {"a.jpg", "b.jpg", "c.jpg"}) {
            QVERIFY(writeFileOfSize(dir.filePath(name), 1));
        }

        ImageCatalog catalog;
        const QStringList result =
            catalog.loadFolder(dir.path(), true, SortKey::Name, /*ascending=*/false);

        QStringList names;
        for (const QString &p : result) {
            names.append(QFileInfo(p).fileName());
        }
        const QStringList expected = {"c.jpg", "b.jpg", "a.jpg"};
        QCOMPARE(names, expected);
    }

    void catalog_sortBySize()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(writeFileOfSize(dir.filePath("small.jpg"), 100));
        QVERIFY(writeFileOfSize(dir.filePath("big.jpg"), 5000));
        QVERIFY(writeFileOfSize(dir.filePath("medium.jpg"), 1000));

        ImageCatalog catalog;

        const QStringList asc =
            catalog.loadFolder(dir.path(), true, SortKey::Size, /*ascending=*/true);
        QCOMPARE(QFileInfo(asc.first()).fileName(), QString("small.jpg"));
        QCOMPARE(QFileInfo(asc.last()).fileName(), QString("big.jpg"));

        const QStringList desc =
            catalog.loadFolder(dir.path(), true, SortKey::Size, /*ascending=*/false);
        QCOMPARE(QFileInfo(desc.first()).fileName(), QString("big.jpg"));
        QCOMPARE(QFileInfo(desc.last()).fileName(), QString("small.jpg"));
    }

    void catalog_sortByDate()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        // Vytvořit soubory a nastavit jim různé časy poslední změny.
        const QString older = dir.filePath("older.jpg");
        const QString newer = dir.filePath("newer.jpg");
        QVERIFY(writeFileOfSize(older, 1));
        QVERIFY(writeFileOfSize(newer, 1));

        QFile fOlder(older);
        QVERIFY(fOlder.open(QIODevice::ReadWrite));
        fOlder.setFileTime(QDateTime::currentDateTime().addDays(-2),
                           QFileDevice::FileModificationTime);
        fOlder.close();

        QFile fNewer(newer);
        QVERIFY(fNewer.open(QIODevice::ReadWrite));
        fNewer.setFileTime(QDateTime::currentDateTime(),
                           QFileDevice::FileModificationTime);
        fNewer.close();

        ImageCatalog catalog;
        const QStringList asc =
            catalog.loadFolder(dir.path(), true, SortKey::Date, /*ascending=*/true);
        QCOMPARE(QFileInfo(asc.first()).fileName(), QString("older.jpg"));
        QCOMPARE(QFileInfo(asc.last()).fileName(), QString("newer.jpg"));
    }

    void catalog_pdfInclusionToggle()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(writeFileOfSize(dir.filePath("photo.jpg"), 1));
        QVERIFY(writeFileOfSize(dir.filePath("doc.pdf"), 1));
        QVERIFY(writeFileOfSize(dir.filePath("notes.txt"), 1));   // nepodporováno

        ImageCatalog catalog;

        const QStringList withPdf = catalog.loadFolder(dir.path(), true);
        QCOMPARE(withPdf.size(), 2);   // jpg + pdf

        const QStringList withoutPdf = catalog.loadFolder(dir.path(), false);
        QCOMPARE(withoutPdf.size(), 1);   // jen jpg
        QCOMPARE(QFileInfo(withoutPdf.first()).fileName(), QString("photo.jpg"));
    }

#ifndef Q_OS_WIN
    // Řazení podle data / velikosti dřív ukázalo nečitelnou složku jako prázdnou.
    void imageCatalog_unreadableFolderIsAnErrorForEverySortKey()
    {
        QTemporaryDir dir;
        const QString sub = dir.filePath("locked");
        QVERIFY(QDir().mkdir(sub));
        QVERIFY(QFile::setPermissions(sub, QFileDevice::WriteOwner | QFileDevice::ExeOwner));
        auto restore = qScopeGuard([&] {
            QFile::setPermissions(sub, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
        });
        for (const SortKey key : {SortKey::Name, SortKey::Date, SortKey::Size}) {
            QVERIFY_THROWS_EXCEPTION(std::runtime_error, (void)ImageCatalog().loadFolder(sub, true, key));
        }
    }
#endif

    void catalog_missingFolderThrows()
    {
        ImageCatalog catalog;
        bool threw = false;
        try {
            catalog.loadFolder("/nonexistent/path/xyz123", true);
        } catch (const std::exception &) {
            threw = true;
        }
        QVERIFY(threw);
    }

    // ── ImageLoader::cacheKey ────────────────────────────────────────────────
    void cacheKey_includesSize()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("a.bin");

        QVERIFY(writeFileOfSize(path, 100));
        const QString key100 = ImageLoader::cacheKey(path);

        // Stejná cesta, jiná velikost → jiný klíč (chrání před mtime kolizí
        // ve stejné sekundě, kdy se obsah liší velikostí).
        QVERIFY(writeFileOfSize(path, 200));
        const QString key200 = ImageLoader::cacheKey(path);

        QVERIFY(key100 != key200);
        QVERIFY(key100.contains(path));   // klíč obsahuje cestu
    }

    void cacheKey_stableForSameFile()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("b.bin");
        QVERIFY(writeFileOfSize(path, 50));

        const QString first = ImageLoader::cacheKey(path);
        const QString second = ImageLoader::cacheKey(path);
        QCOMPARE(first, second);   // beze změny souboru je klíč stabilní
    }

    // ── ThumbnailCacheManager::calculateCacheSize ────────────────────────────
    void cacheSize_sumsFiles()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir(dir.path()).mkpath("ab"));
        QVERIFY(writeFileOfSize(dir.filePath("ab/t1.thumb"), 1000));
        QVERIFY(writeFileOfSize(dir.filePath("ab/t2.thumb"), 2000));
        QVERIFY(writeFileOfSize(dir.filePath("ab/t3.thumb"), 3000));

        const qint64 size = ThumbnailCacheManager::calculateCacheSize(dir.path());
        QCOMPARE(size, qint64(6000));
    }

    void cacheSize_emptyDirIsZero()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QCOMPARE(ThumbnailCacheManager::calculateCacheSize(dir.path()), qint64(0));
    }

    void cacheSize_nonexistentDirIsZero()
    {
        QCOMPARE(ThumbnailCacheManager::calculateCacheSize("/nonexistent/xyz123"),
                 qint64(0));
    }

    void cleanup_belowLimitKeepsFiles()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        // Malá cache hluboko pod limitem 500 MB — nic se nesmí smazat,
        // i kdyby byly soubory staré (logika maže až při dosažení limitu).
        QVERIFY(writeFileOfSize(dir.filePath("keep.png"), 1000));

        ThumbnailCacheManager::cleanupIfNeeded(dir.path());

        QVERIFY(QFile::exists(dir.filePath("keep.png")));
    }

    // ── ImageCatalog: hraniční případy ──────────────────────────────────────
    void catalog_emptyFolderReturnsEmpty()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        ImageCatalog catalog;
        const QStringList result = catalog.loadFolder(dir.path(), true);
        QVERIFY(result.isEmpty());
    }

    void catalog_singleFileReturnsOne()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(writeFileOfSize(dir.filePath("only.jpg"), 1));

        ImageCatalog catalog;
        const QStringList result = catalog.loadFolder(dir.path(), true);
        QCOMPARE(result.size(), 1);
        QCOMPARE(QFileInfo(result.first()).fileName(), QString("only.jpg"));
    }

    void catalog_unsupportedFilesIgnored()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(writeFileOfSize(dir.filePath("image.jpg"), 1));
        QVERIFY(writeFileOfSize(dir.filePath("document.txt"), 1));
        QVERIFY(writeFileOfSize(dir.filePath("binary.exe"), 1));

        ImageCatalog catalog;
        const QStringList result = catalog.loadFolder(dir.path(), false);
        QCOMPARE(result.size(), 1);
    }

    // ── FolderNavigator ──────────────────────────────────────────────────────
    void folderNavigator_siblingBeforeAfter()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir(dir.path()).mkdir("Alfa"));
        QVERIFY(QDir(dir.path()).mkdir("Beta"));
        QVERIFY(QDir(dir.path()).mkdir("Gama"));

        const QString current = dir.filePath("Beta");

        const FolderNavResult before = FolderNavigator::siblingBefore(current);
        QVERIFY(before.available);
        QCOMPARE(before.name, QStringLiteral("Alfa"));
        QCOMPARE(before.count, 1);

        const FolderNavResult after = FolderNavigator::siblingAfter(current);
        QVERIFY(after.available);
        QCOMPARE(after.name, QStringLiteral("Gama"));
        QCOMPARE(after.count, 1);
    }

    // siblings() musí vracet přesně to, co dřív siblingBefore()+siblingAfter()
    // volané zvlášť — je to jen sdílený jeden výpis rodičovské složky pro oba
    // směry místo dvou (viz refreshFolderNavData(), kde na síťovém disku
    // duplicitní výpis znatelně prodlužoval čekání).
    void folderNavigator_siblingsMatchesSeparateCalls()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir(dir.path()).mkdir("Alfa"));
        QVERIFY(QDir(dir.path()).mkdir("Beta"));
        QVERIFY(QDir(dir.path()).mkdir("Gama"));

        const QString current = dir.filePath("Beta");
        const FolderNavSiblings sib = FolderNavigator::siblings(current);

        QCOMPARE(sib.before.available, FolderNavigator::siblingBefore(current).available);
        QCOMPARE(sib.before.name, FolderNavigator::siblingBefore(current).name);
        QCOMPARE(sib.before.count, FolderNavigator::siblingBefore(current).count);
        QCOMPARE(sib.after.available, FolderNavigator::siblingAfter(current).available);
        QCOMPARE(sib.after.name, FolderNavigator::siblingAfter(current).name);
        QCOMPARE(sib.after.count, FolderNavigator::siblingAfter(current).count);

        QCOMPARE(sib.before.name, QStringLiteral("Alfa"));
        QCOMPARE(sib.after.name, QStringLiteral("Gama"));
    }

    // siblingsFromParentListing() musí spočítat před/po ze SPRÁVNÉ POZICE
    // dané složky v seznamu, ne z pozice nějaké jiné — sdílený seznam jmen
    // (přečtený jednou pro celou složku) se v MainWindow mezipaměti nabízí
    // pro RŮZNÉ aktuální složky se stejným rodičem, a pro každou z nich musí
    // vrátit JEJÍ VLASTNÍ sousedy, ne sousedy toho, pro koho se seznam
    // původně četl.
    void folderNavigator_siblingsFromParentListing_usesCorrectPosition()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir(dir.path()).mkdir("Alfa"));
        QVERIFY(QDir(dir.path()).mkdir("Beta"));
        QVERIFY(QDir(dir.path()).mkdir("Gama"));
        QVERIFY(QDir(dir.path()).mkdir("Delta"));

        const QStringList names = FolderNavigator::subfolderNames(dir.path());
        QCOMPARE(names, (QStringList{"Alfa", "Beta", "Delta", "Gama"}));

        // Stejný seznam (jeden výpis), ale dvě RŮZNÉ "aktuální" složky —
        // Beta a Delta musí dostat každá SVÉ sousedy, ne ty samé.
        const FolderNavSiblings forBeta =
            FolderNavigator::siblingsFromParentListing(dir.filePath("Beta"), names);
        QCOMPARE(forBeta.before.name, QStringLiteral("Alfa"));
        QCOMPARE(forBeta.after.name, QStringLiteral("Delta"));

        const FolderNavSiblings forDelta =
            FolderNavigator::siblingsFromParentListing(dir.filePath("Delta"), names);
        QCOMPARE(forDelta.before.name, QStringLiteral("Beta"));
        QCOMPARE(forDelta.after.name, QStringLiteral("Gama"));

        // Výsledek pro Delta se nesmí shodovat s výsledkem pro Beta (to byla
        // přesně ta chyba — "po" u Delty ukazovalo na Deltu samotnou).
        QVERIFY(forDelta.after.name != forBeta.after.name);
    }

    void folderNavigator_edgesHaveNoSibling()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir(dir.path()).mkdir("Alfa"));
        QVERIFY(QDir(dir.path()).mkdir("Beta"));

        const FolderNavResult before = FolderNavigator::siblingBefore(dir.filePath("Alfa"));
        QVERIFY(!before.available);
        QCOMPARE(before.count, 0);

        const FolderNavResult after = FolderNavigator::siblingAfter(dir.filePath("Beta"));
        QVERIFY(!after.available);
        QCOMPARE(after.count, 0);
    }

    void folderNavigator_excludesDeleteFolderAsSibling()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir(dir.path()).mkdir("Alfa"));
        QVERIFY(QDir(dir.path()).mkdir("Delete"));
        QVERIFY(QDir(dir.path()).mkdir("Zeta"));

        const FolderNavResult after = FolderNavigator::siblingAfter(dir.filePath("Alfa"));
        QVERIFY(after.available);
        QCOMPARE(after.name, QStringLiteral("Zeta"));   // "Delete" přeskočena
        QCOMPARE(after.count, 1);
    }

    void folderNavigator_excludesDeleteFolderAsSubfolder()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir(dir.path()).mkdir("Delete"));
        QVERIFY(QDir(dir.path()).mkdir("SubA"));

        const FolderNavResult down = FolderNavigator::firstSubfolder(dir.path());
        QVERIFY(down.available);
        QCOMPARE(down.name, QStringLiteral("SubA"));
        QCOMPARE(down.count, 1);   // "Delete" se nepočítá
    }

    void folderNavigator_firstSubfolderNaturalSort()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir(dir.path()).mkdir("Sub10"));
        QVERIFY(QDir(dir.path()).mkdir("Sub2"));
        QVERIFY(QDir(dir.path()).mkdir("Sub1"));

        const FolderNavResult down = FolderNavigator::firstSubfolder(dir.path());
        QVERIFY(down.available);
        QCOMPARE(down.name, QStringLiteral("Sub1"));
        QCOMPARE(down.count, 3);
    }

    void folderNavigator_noSubfoldersUnavailable()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        const FolderNavResult down = FolderNavigator::firstSubfolder(dir.path());
        QVERIFY(!down.available);
        QCOMPARE(down.count, 0);
    }

    void folderNavigator_parentFolder()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir(dir.path()).mkdir("Beta"));

        const FolderNavResult up = FolderNavigator::parentFolder(dir.filePath("Beta"));
        QVERIFY(up.available);
        QCOMPARE(up.count, 1);
        QCOMPARE(QDir(up.path).canonicalPath(), QDir(dir.path()).canonicalPath());
    }

    void folderNavigator_parentUnavailableAtFilesystemRoot()
    {
        const FolderNavResult up = FolderNavigator::parentFolder(QDir::rootPath());
        QVERIFY(!up.available);
        QCOMPARE(up.count, 0);
    }

    // ── CompanionFinder ──────────────────────────────────────────────────────
    static QStringList companionNames(const QStringList &paths)
    {
        QStringList names;
        for (const QString &p : paths) {
            names.append(QFileInfo(p).fileName());
        }
        names.sort();
        return names;
    }

    void companionFinder_findsVideoAndImageOfSameBase()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(writeFileOfSize(dir.filePath("123.jpg"), 1));
        QVERIFY(writeFileOfSize(dir.filePath("123.mp4"), 1));   // video (opačná kategorie)
        QVERIFY(writeFileOfSize(dir.filePath("123.png"), 1));   // obrázek (STEJNÁ kategorie)
        QVERIFY(writeFileOfSize(dir.filePath("999.jpg"), 1));   // jiný základ názvu

        const QStringList found = CompanionFinder::findCompanions(dir.filePath("123.jpg"));
        QCOMPARE(companionNames(found),
                 (QStringList{QStringLiteral("123.mp4")}));
    }

    // Nové ochrany proti zamrznutí a zneužití názvu.
    void textDocument_boundsTableGridAndMarkdownTables()
    {
        const QString grid = QStringLiteral("<table><tr>") + QStringLiteral("<td>").repeated(1000)
                             + QStringLiteral("<tr>").repeated(1000) + QStringLiteral("</table>");
        QVERIFY(!textdoc::limitTableNesting(grid, 8).contains(QStringLiteral("<table")));
        const QString small = QStringLiteral("<table><tr><td>a</td><td>b</td></tr></table>");
        QCOMPARE(textdoc::limitTableNesting(small, 8), small);
        QCOMPARE(textdoc::limitTableNesting(QStringLiteral("<cite>").repeated(1000), 8)
                     .count(QStringLiteral("<cite>")), 40);

        const QString wide = QStringLiteral("|") + QStringLiteral("a|").repeated(100)
                             + QStringLiteral("\n|") + QStringLiteral("-|").repeated(100)
                             + QStringLiteral("\n") + QStringLiteral("x\n").repeated(2000);
        QVERIFY(textdoc::hasHugeMarkdownTable(wide));
        QVERIFY(!textdoc::hasHugeMarkdownTable(QStringLiteral("a|b\n-|-\n1|2\n\nx\n").repeated(10)));
        QCOMPARE(shownName(QStringLiteral("<b>x</b>.jpg")), QStringLiteral("‹b›x‹/b›.jpg"));
    }

    void companionFinder_videoFindsImage()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(writeFileOfSize(dir.filePath("abc.mkv"), 1));
        QVERIFY(writeFileOfSize(dir.filePath("abc.jpg"), 1));

        const QStringList found = CompanionFinder::findCompanions(dir.filePath("abc.mkv"));
        QCOMPARE(companionNames(found), (QStringList{QStringLiteral("abc.jpg")}));
    }

    void companionFinder_multipleCompanions()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(writeFileOfSize(dir.filePath("abc.jpg"), 1));
        QVERIFY(writeFileOfSize(dir.filePath("abc.mp4"), 1));
        QVERIFY(writeFileOfSize(dir.filePath("abc.mkv"), 1));

        const QStringList found = CompanionFinder::findCompanions(dir.filePath("abc.jpg"));
        QCOMPARE(found.size(), 2);
        QCOMPARE(companionNames(found),
                 (QStringList{QStringLiteral("abc.mkv"), QStringLiteral("abc.mp4")}));
    }

    void companionFinder_noCompanions()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(writeFileOfSize(dir.filePath("solo.jpg"), 1));

        QVERIFY(CompanionFinder::findCompanions(dir.filePath("solo.jpg")).isEmpty());
    }

    void companionFinder_excludesSelf()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(writeFileOfSize(dir.filePath("x.jpg"), 1));

        const QStringList found = CompanionFinder::findCompanions(dir.filePath("x.jpg"));
        QVERIFY(!found.contains(dir.filePath("x.jpg")));
        QVERIFY(found.isEmpty());
    }

    void companionFinder_pdfNeverPairs()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(writeFileOfSize(dir.filePath("doc.jpg"), 1));
        QVERIFY(writeFileOfSize(dir.filePath("doc.pdf"), 1));

        // Obrázek nesmí najít PDF jako pár.
        const QStringList fromImage = CompanionFinder::findCompanions(dir.filePath("doc.jpg"));
        QVERIFY(fromImage.isEmpty());

        // PDF jako zdroj se nikdy nepáruje (vrací prázdné).
        const QStringList fromPdf = CompanionFinder::findCompanions(dir.filePath("doc.pdf"));
        QVERIFY(fromPdf.isEmpty());
    }

    void companionFinder_caseInsensitiveBaseName()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(writeFileOfSize(dir.filePath("Photo.jpg"), 1));
        QVERIFY(writeFileOfSize(dir.filePath("photo.mp4"), 1));   // liší se jen velikostí písmen

        const QStringList found = CompanionFinder::findCompanions(dir.filePath("Photo.jpg"));
        QCOMPARE(companionNames(found), (QStringList{QStringLiteral("photo.mp4")}));
    }

    // ── FileNaming ───────────────────────────────────────────────────────────
    // Sestavování cílových cest pro skupinu (aktivní soubor + jeho páry).
    // Sdílí ho přejmenování i přesun; historicky tu byly obě chyby s párováním.
    void fileNaming_groupKeepsOwnExtensions()
    {
        const QStringList files = {"/src/dovolena.jpg", "/src/dovolena.mp4"};
        const QStringList targets =
            filenaming::groupTargetPaths(files, "/cil", "leto");

        QCOMPARE(targets.size(), 2);
        QCOMPARE(targets.at(0), QStringLiteral("/cil/leto.jpg"));
        QCOMPARE(targets.at(1), QStringLiteral("/cil/leto.mp4"));
    }

    void fileNaming_multipleDotsKeepOnlyLastAsSuffix()
    {
        // "dovolena.2024.01.jpg" — příponou je jen "jpg", zbytek patří k názvu.
        // Kdyby se použilo completeSuffix(), vznikl by "leto.2024.01.jpg".
        const QStringList targets = filenaming::groupTargetPaths(
            {"/src/dovolena.2024.01.jpg"}, "/cil", "leto");

        QCOMPARE(targets.size(), 1);
        QCOMPARE(targets.at(0), QStringLiteral("/cil/leto.jpg"));
    }

    void fileNaming_fileWithoutExtension()
    {
        const QStringList targets =
            filenaming::groupTargetPaths({"/src/README"}, "/cil", "poznamky");

        QCOMPARE(targets.size(), 1);
        QCOMPARE(targets.at(0), QStringLiteral("/cil/poznamky"));
    }

    void fileNaming_preservesOrderForIndexPairing()
    {
        // Volající páruje zdroj → cíl podle indexu, pořadí musí sedět.
        const QStringList files = {"/src/a.mp4", "/src/a.jpg", "/src/a.png"};
        const QStringList targets = filenaming::groupTargetPaths(files, "/cil", "b");

        QCOMPARE(targets.size(), files.size());
        QCOMPARE(targets.at(0), QStringLiteral("/cil/b.mp4"));
        QCOMPARE(targets.at(1), QStringLiteral("/cil/b.jpg"));
        QCOMPARE(targets.at(2), QStringLiteral("/cil/b.png"));
    }

    void fileNaming_emptyInputGivesEmptyOutput()
    {
        QVERIFY(filenaming::groupTargetPaths({}, "/cil", "x").isEmpty());
        QVERIFY(filenaming::groupTargetPaths({}, "/cil").isEmpty());
    }

    void fileNaming_keepNamesVariantPreservesFileNames()
    {
        const QStringList files = {"/src/a.JPG", "/src/slozka/b.mp4"};
        const QStringList targets = filenaming::groupTargetPaths(files, "/cil");

        QCOMPARE(targets.at(0), QStringLiteral("/cil/a.JPG"));   // velikost písmen beze změny
        QCOMPARE(targets.at(1), QStringLiteral("/cil/b.mp4"));   // jen jméno, ne podsložka
    }

    void fileNaming_firstExistingTargetDetectsCollision()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString taken = dir.filePath("obsazeno.mp4");
        QVERIFY(writeFileOfSize(taken, 1));

        // Kolize až u DRUHÉHO souboru skupiny (typicky párové video) —
        // kontrola musí projít celou skupinu, ne jen aktivní soubor.
        const QStringList targets = {dir.filePath("volno.jpg"), taken};
        QCOMPARE(filenaming::firstExistingTarget(targets), taken);
    }

    void fileNaming_firstExistingTargetEmptyWhenNoCollision()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QStringList targets = {dir.filePath("a.jpg"), dir.filePath("a.mp4")};
        QVERIFY(filenaming::firstExistingTarget(targets).isEmpty());
    }

    // ── CategoryManager ──────────────────────────────────────────────────────
    // CategoryManager si spravuje vlastní unikátní název spojení a uvolní ho ve
    // svém destruktoru, takže testy nemusejí nic uklízet.

    void categoryManager_createAndRead()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        CategoryManager mgr(dir.filePath("labels.db"));

        QVERIFY(mgr.lastError().isEmpty());
        QVERIFY(mgr.allCategories().isEmpty());

        const Category cat = mgr.addCategory(QStringLiteral("Práce"), QColor("#FF0000"));
        QVERIFY(cat.id > 0);
        QCOMPARE(cat.name, QStringLiteral("Práce"));
        QCOMPARE(cat.color, QColor("#FF0000"));
        QVERIFY(mgr.lastError().isEmpty());

        const QList<Category> all = mgr.allCategories();
        QCOMPARE(all.size(), 1);
        QCOMPARE(all.first().name, QStringLiteral("Práce"));
    }

    void categoryManager_duplicateNameFails()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        CategoryManager mgr(dir.filePath("labels.db"));

        QVERIFY(mgr.addCategory(QStringLiteral("Dovolená")).id > 0);
        // Druhé vložení se stejným jménem musí selhat
        const Category dup = mgr.addCategory(QStringLiteral("Dovolená"));
        QCOMPARE(dup.id, -1);
        QVERIFY(!mgr.lastError().isEmpty());
    }

    void categoryManager_delete()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        CategoryManager mgr(dir.filePath("labels.db"));

        const Category cat = mgr.addCategory(QStringLiteral("Dočasný"));
        QVERIFY(cat.id > 0);

        mgr.deleteCategory(cat.id);
        QVERIFY(mgr.lastError().isEmpty());
        QVERIFY(mgr.allCategories().isEmpty());
    }

    void categoryManager_rename()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        CategoryManager mgr(dir.filePath("labels.db"));

        const Category cat = mgr.addCategory(QStringLiteral("Starý název"));
        QVERIFY(mgr.updateCategory(cat.id, QStringLiteral("Nový název"), QColor()));

        const QList<Category> all = mgr.allCategories();
        QCOMPARE(all.first().name, QStringLiteral("Nový název"));
    }

    void categoryManager_renameToDuplicateFails()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        CategoryManager mgr(dir.filePath("labels.db"));

        mgr.addCategory(QStringLiteral("A"));
        const Category b = mgr.addCategory(QStringLiteral("B"));
        // Přejmenovat B → A musí selhat
        QVERIFY(!mgr.updateCategory(b.id, QStringLiteral("A"), QColor()));
    }

    void categoryManager_assignAndRead()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        CategoryManager mgr(dir.filePath("labels.db"));

        const Category cat = mgr.addCategory(QStringLiteral("Štítek"));
        const QString img = QStringLiteral("/tmp/foto.jpg");

        mgr.assignCategory(img, cat.id);
        QVERIFY(mgr.lastError().isEmpty());

        const QList<Category> assigned = mgr.categoriesForImage(img);
        QCOMPARE(assigned.size(), 1);
        QCOMPARE(assigned.first().id, cat.id);
    }

    void categoryManager_maxFiveLabels()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        CategoryManager mgr(dir.filePath("labels.db"));

        const QString img = QStringLiteral("/tmp/foto.jpg");
        // Vytvořit a přiřadit 6 štítků; 6. musí být tiše ignorováno
        for (int i = 1; i <= 6; ++i) {
            const Category cat = mgr.addCategory(QString("Label%1").arg(i));
            QVERIFY(cat.id > 0);
            mgr.assignCategory(img, cat.id);
        }

        const QList<Category> assigned = mgr.categoriesForImage(img);
        QCOMPARE(assigned.size(), 5);   // max 5
    }

    void categoryManager_unassignAll()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        CategoryManager mgr(dir.filePath("labels.db"));

        const QString img = QStringLiteral("/tmp/foto.jpg");
        for (int i = 1; i <= 3; ++i) {
            const Category cat = mgr.addCategory(QString("L%1").arg(i));
            mgr.assignCategory(img, cat.id);
        }
        QCOMPARE(mgr.categoriesForImage(img).size(), 3);

        mgr.unassignAll(img);
        QVERIFY(mgr.categoriesForImage(img).isEmpty());
    }

    void categoryManager_deleteCascadesToAssignments()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        CategoryManager mgr(dir.filePath("labels.db"));

        const Category cat = mgr.addCategory(QStringLiteral("Dočasný"));
        const QString img = QStringLiteral("/tmp/foto.jpg");
        mgr.assignCategory(img, cat.id);
        QCOMPARE(mgr.categoriesForImage(img).size(), 1);

        mgr.deleteCategory(cat.id);
        // Kaskádové smazání — přiřazení musí zmizet
        QVERIFY(mgr.categoriesForImage(img).isEmpty());
    }

    void categoryManager_filterByCategory()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        CategoryManager mgr(dir.filePath("labels.db"));

        const Category red = mgr.addCategory(QStringLiteral("Červená"), QColor("#FF0000"));
        const Category blue = mgr.addCategory(QStringLiteral("Modrá"), QColor("#0000FF"));

        const QString img1 = QStringLiteral("/tmp/a.jpg");
        const QString img2 = QStringLiteral("/tmp/b.jpg");
        mgr.assignCategory(img1, red.id);
        mgr.assignCategory(img2, blue.id);
        mgr.assignCategory(img2, red.id);   // img2 má oba štítky

        // Filtr na červenou → img1 + img2
        const QStringList byRed = mgr.imagePathsWithAllCategories({red.id});
        QCOMPARE(byRed.size(), 2);

        // Filtr na oba → jen img2
        const QStringList byBoth = mgr.imagePathsWithAllCategories({red.id, blue.id});
        QCOMPARE(byBoth.size(), 1);
        QCOMPARE(byBoth.first(), img2);

        // Prázdný filtr → všechny cesty
        const QStringList all = mgr.imagePathsWithAllCategories({});
        QVERIFY(all.size() >= 2);
    }

    void categoryManager_renameImagePath()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        CategoryManager mgr(dir.filePath("labels.db"));

        const Category cat = mgr.addCategory(QStringLiteral("Cestovní"));
        const QString oldPath = QStringLiteral("/tmp/stary.jpg");
        const QString newPath = QStringLiteral("/tmp/novy.jpg");
        mgr.assignCategory(oldPath, cat.id);

        mgr.renameImagePath(oldPath, newPath);

        QVERIFY(mgr.categoriesForImage(oldPath).isEmpty());
        QCOMPARE(mgr.categoriesForImage(newPath).size(), 1);
        QCOMPARE(mgr.categoriesForImage(newPath).first().id, cat.id);

        // Kolize: nová cesta už stejný štítek má — nesmí skončit chybou
        // ani duplicitou.
        mgr.assignCategory(oldPath, cat.id);
        mgr.renameImagePath(oldPath, newPath);
        QVERIFY(mgr.categoriesForImage(oldPath).isEmpty());
        QCOMPARE(mgr.categoriesForImage(newPath).size(), 1);
    }

    void categoryManager_migrationCleansOrphanedAssignments()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dbPath = dir.filePath("labels.db");

        // Simulovat databázi z v1: orphan řádek v image_categories
        // a verze schématu 1 (FK bez PRAGMA nevynucené).
        {
            const QString conn = QStringLiteral("orphan_setup");
            {
                QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
                db.setDatabaseName(dbPath);
                QVERIFY(db.open());
                QSqlQuery q(db);
                QVERIFY(q.exec("CREATE TABLE categories (id INTEGER PRIMARY KEY AUTOINCREMENT,"
                               " name TEXT NOT NULL UNIQUE, color TEXT NOT NULL)"));
                QVERIFY(q.exec("CREATE TABLE image_categories (image_path TEXT NOT NULL,"
                               " category_id INTEGER NOT NULL,"
                               " PRIMARY KEY (image_path, category_id),"
                               " FOREIGN KEY (category_id) REFERENCES categories(id) ON DELETE CASCADE)"));
                QVERIFY(q.exec("CREATE TABLE schema_version (version INTEGER NOT NULL)"));
                QVERIFY(q.exec("INSERT INTO schema_version (version) VALUES (1)"));
                // Orphan: category_id 99 neexistuje
                QVERIFY(q.exec("INSERT INTO image_categories (image_path, category_id)"
                               " VALUES ('/tmp/x.jpg', 99)"));
                db.close();
            }
            QSqlDatabase::removeDatabase(conn);
        }

        // Otevření přes CategoryManager spustí migraci na v2 → úklid orphanů.
        CategoryManager mgr(dbPath);

        {
            const QString conn = QStringLiteral("orphan_check");
            int orphans = -1;
            int version = 0;
            {
                QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
                db.setDatabaseName(dbPath);
                QVERIFY(db.open());
                QSqlQuery q(db);
                QVERIFY(q.exec("SELECT COUNT(*) FROM image_categories"));
                QVERIFY(q.next());
                orphans = q.value(0).toInt();
                QVERIFY(q.exec("SELECT version FROM schema_version"));
                QVERIFY(q.next());
                version = q.value(0).toInt();
                db.close();
            }
            QSqlDatabase::removeDatabase(conn);
            QCOMPARE(orphans, 0);
            QCOMPARE(version, 2);
        }
    }

    // Filtrovací lišta štítků se ptá na kategorie použité ve VŠECH souborech
    // složky. Jedním dotazem by to u velkých složek překročilo limit SQLite na
    // počet vázaných parametrů a tiše selhalo — dotaz se proto dávkuje.
    void categoryManager_usedCategoriesHandlesLargeFolder()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        CategoryManager mgr(dir.filePath("labels.db"));

        const Category first = mgr.addCategory(QStringLiteral("První"), QColor("#FF0000"));
        const Category last  = mgr.addCategory(QStringLiteral("Zzz"), QColor("#00FF00"));
        QVERIFY(first.id > 0);
        QVERIFY(last.id > 0);

        // Výrazně nad velikostí dávky (500) i nad historickým limitem 999.
        constexpr int kPathCount = 2500;
        QStringList paths;
        paths.reserve(kPathCount);
        for (int i = 0; i < kPathCount; ++i) {
            paths.append(QStringLiteral("/tmp/slozka/img%1.jpg").arg(i));
        }

        // Štítky přiřadit až souborům z různých dávek — první a poslední.
        mgr.assignCategory(paths.first(), first.id);
        mgr.assignCategory(paths.last(), last.id);

        const QList<Category> used = mgr.categoriesUsedInPaths(paths);
        QCOMPARE(used.size(), 2);
        // Výsledek musí zůstat seřazený podle názvu i po sloučení dávek.
        QCOMPARE(used.at(0).name, QStringLiteral("První"));
        QCOMPARE(used.at(1).name, QStringLiteral("Zzz"));
    }

    void categoryManager_usedCategoriesDeduplicatesAcrossBatches()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        CategoryManager mgr(dir.filePath("labels.db"));

        const Category cat = mgr.addCategory(QStringLiteral("Sdílený"), QColor("#0000FF"));
        QVERIFY(cat.id > 0);

        QStringList paths;
        for (int i = 0; i < 1200; ++i) {
            paths.append(QStringLiteral("/tmp/x/img%1.jpg").arg(i));
        }
        // Stejný štítek na souborech ve třech různých dávkách.
        mgr.assignCategory(paths.at(0), cat.id);
        mgr.assignCategory(paths.at(600), cat.id);
        mgr.assignCategory(paths.at(1100), cat.id);

        const QList<Category> used = mgr.categoriesUsedInPaths(paths);
        QCOMPARE(used.size(), 1);   // ne třikrát
    }

    void categoryManager_schemaVersionIsCurrent()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dbPath = dir.filePath("labels.db");
        CategoryManager mgr(dbPath);

        int version = 0;
        {
            // CategoryManager používá interní unikátní název spojení; otevřeme
            // proto vlastní nezávislé spojení ke stejnému souboru DB.
            // QSqlQuery musí být zničen před removeDatabase (jinak Qt varuje).
            const QString conn = QStringLiteral("schema_version_probe");
            QSqlDatabase db = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), conn);
            db.setDatabaseName(dbPath);
            QVERIFY(db.open());
            {
                QSqlQuery q(db);
                QVERIFY(q.exec("SELECT version FROM schema_version"));
                QVERIFY(q.next());
                version = q.value(0).toInt();
            }
            db.close();
            QSqlDatabase::removeDatabase(conn);
        }
        QCOMPARE(version, 2);
    }

    // ── SettingsManager ──────────────────────────────────────────────────────
    // Testy používají jedinečné jméno aplikace → vlastní INI soubor (v testovacím
    // umístění, viz initTestCase), který po sobě uklidí.
    void settingsManager_versionIsCurrent()
    {
        settingsManagerSetup();
        SettingsManager mgr;
        QCOMPARE(mgr.settingsVersion(), SettingsManager::kCurrentSettingsVersion);
        QFile::remove(SettingsManager::configFilePath());
    }

    void settingsManager_lastFolderRoundtrip()
    {
        settingsManagerSetup();
        SettingsManager mgr;
        const QString folder = QStringLiteral("/Users/test/photos");
        mgr.setLastFolder(folder);
        QCOMPARE(mgr.lastFolder(), folder);
        QFile::remove(SettingsManager::configFilePath());
    }

    void settingsManager_sortKeyRoundtrip()
    {
        settingsManagerSetup();
        SettingsManager mgr;
        mgr.setSortKey(2);
        QCOMPARE(mgr.sortKey(), 2);
        mgr.setSortKey(0);
        QCOMPARE(mgr.sortKey(), 0);
        QFile::remove(SettingsManager::configFilePath());
    }

    void settingsManager_boolDefaults()
    {
        settingsManagerSetup();
        SettingsManager mgr;
        // Výchozí hodnoty nesmí způsobit crash ani vrátit nesmyslný výsledek
        QVERIFY(mgr.sortAscending());             // výchozí: vzestupně
        QVERIFY(mgr.thumbnailCacheEnabled());     // výchozí: cache zapnutá
        QFile::remove(SettingsManager::configFilePath());
    }

    void settingsManager_windowGeometryRoundtrip()
    {
        settingsManagerSetup();
        SettingsManager mgr;
        const QByteArray geom = QByteArray::fromHex("deadbeef");
        mgr.setWindowGeometry(geom);
        QCOMPARE(mgr.windowGeometry(), geom);
        QFile::remove(SettingsManager::configFilePath());
    }

    // ── SlideshowController ──────────────────────────────────────────────────
    void slideshow_initiallyNotRunning()
    {
        SlideshowController ctrl;
        QVERIFY(!ctrl.isRunning());
        QCOMPARE(ctrl.intervalMs(), SlideshowController::DefaultIntervalMs);
    }

    void slideshow_startStop()
    {
        SlideshowController ctrl;
        ctrl.start();
        QVERIFY(ctrl.isRunning());
        ctrl.stop();
        QVERIFY(!ctrl.isRunning());
    }

    void slideshow_toggle()
    {
        SlideshowController ctrl;
        QVERIFY(!ctrl.isRunning());
        ctrl.toggle();
        QVERIFY(ctrl.isRunning());
        ctrl.toggle();
        QVERIFY(!ctrl.isRunning());
    }

    void slideshow_setIntervalClampsToMinimum()
    {
        SlideshowController ctrl;
        ctrl.setInterval(10);   // pod minimem (500 ms)
        QVERIFY(ctrl.intervalMs() >= SlideshowController::MinimumIntervalMs);
    }

    void slideshow_setIntervalValid()
    {
        SlideshowController ctrl;
        ctrl.setInterval(5000);
        QCOMPARE(ctrl.intervalMs(), 5000);
    }

    void slideshow_signalEmittedWhenRunning()
    {
        SlideshowController ctrl;
        QSignalSpy spy(&ctrl, &SlideshowController::nextImageRequested);
        ctrl.setInterval(50);   // velmi krátký interval pro test
        ctrl.start();
        // QTRY_VERIFY opakovaně volí event loop, dokud podmínka není splněna
        // nebo nevyprší 2 s timeout — robustnější než pevný qWait.
        QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 2000);
        ctrl.stop();
    }

    void slideshow_noSignalWhenStopped()
    {
        SlideshowController ctrl;
        QSignalSpy spy(&ctrl, &SlideshowController::nextImageRequested);
        ctrl.setInterval(50);
        // Záměrně nespustit — žádný signál nesmí přijít
        QTest::qWait(200);
        QCOMPARE(spy.count(), 0);
    }

    // ── ScreenCapture: úklid dočasných snímků ────────────────────────────────
    // Snímky jsou dočasné (trvale se ukládají přes Uložit jako), bez úklidu by
    // se v temp složce hromadily donekonečna.
    void screenCapture_prunesOldScreenshotsOnly()
    {
        QTemporaryDir temp;   // nesahat na skutečnou složku snímků
        QVERIFY(temp.isValid());
        const QDir dir(temp.path());

        const QString oldFile   = dir.filePath(QStringLiteral("screenshot_pruneTestOld.png"));
        const QString freshFile = dir.filePath(QStringLiteral("screenshot_pruneTestFresh.png"));
        QVERIFY(writeFileOfSize(oldFile, 1));
        QVERIFY(writeFileOfSize(freshFile, 1));

        // Starému souboru posunout čas změny o 48 h zpět.
        {
            QFile f(oldFile);
            QVERIFY(f.open(QIODevice::ReadWrite));
            QVERIFY(f.setFileTime(QDateTime::currentDateTime().addSecs(-48 * 3600),
                                  QFileDevice::FileModificationTime));
            f.close();
        }

        pruneOldScreenshots(dir.path(), /*maxAgeHours=*/24);

        QVERIFY(!QFile::exists(oldFile));    // starší než limit → smazán
        QVERIFY(QFile::exists(freshFile));   // čerstvý → zůstává
    }

    // ── ProfileManager ───────────────────────────────────────────────────────
    // Název profilu jde přímo do cesty adresáře, takže validace je bezpečnostní
    // hranice — viz nameIsValid() a isPathInsideProfilesDir().
    void profileManager_rejectsDotNames()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        ProfileManager mgr(dir.path());

        // ".." by se v profileDir() rozvinulo mimo adresář profilů a
        // deleteProfile() by rekurzivně smazal celou konfiguraci aplikace.
        QVERIFY(!mgr.nameIsValid(QStringLiteral("..")));
        QVERIFY(!mgr.nameIsValid(QStringLiteral(".")));
    }

    void profileManager_rejectsPathSeparators()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        ProfileManager mgr(dir.path());

        QVERIFY(!mgr.nameIsValid(QStringLiteral("../evil")));
        QVERIFY(!mgr.nameIsValid(QStringLiteral("a/b")));
        QVERIFY(!mgr.nameIsValid(QStringLiteral("a\\b")));
        QVERIFY(!mgr.nameIsValid(QStringLiteral("a:b")));
    }

    void profileManager_rejectsTrailingDotAndWhitespace()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        ProfileManager mgr(dir.path());

        // Windows tyto názvy při vytváření adresáře tiše ořízne.
        QVERIFY(!mgr.nameIsValid(QStringLiteral("profil.")));
        QVERIFY(!mgr.nameIsValid(QStringLiteral("profil ")));
        QVERIFY(!mgr.nameIsValid(QStringLiteral(" profil")));
    }

    void profileManager_rejectsEmptyAndOverlong()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        ProfileManager mgr(dir.path());

        QVERIFY(!mgr.nameIsValid(QString()));
        QVERIFY(!mgr.nameIsValid(QString(51, QLatin1Char('a'))));
        QVERIFY(mgr.nameIsValid(QString(50, QLatin1Char('a'))));
    }

    // Názvy lišící se velikostí písmen sdílejí na disku adresář.
#ifdef Q_OS_MACOS
    // Přepsání nesmí zahodit štítky Finderu.
    void saveImageAtomically_keepsExtendedAttributes()
    {
        QTemporaryDir dir;
        const QByteArray path = QFile::encodeName(dir.filePath("a.png"));
        QImage image(4, 4, QImage::Format_RGB32);
        image.fill(Qt::red);
        QVERIFY(image.save(dir.filePath("a.png")));
        QCOMPARE(setxattr(path.constData(), "user.test", "x", 1, 0, 0), 0);
        QVERIFY(pictureviewer::saveImageAtomically(image, dir.filePath("a.png"), "png"));
        QCOMPARE(getxattr(path.constData(), "user.test", nullptr, 0, 0, 0), ssize_t(1));
    }
#endif

    void companions_skipTypeScriptSources()
    {
        QTemporaryDir dir;
        auto write = [&](const char *name, const QByteArray &data) {
            QFile file(dir.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(data);
        };
        write("logo.png", "x");
        write("logo.ts", "export const a = 1;");
        write("clip.png", "x");
        write("clip.ts", "G" + QByteArray(187, '\0') + "G");
        QVERIFY(CompanionFinder::findCompanions(dir.filePath("logo.png")).isEmpty());
        QCOMPARE(CompanionFinder::findCompanions(dir.filePath("clip.png")).size(), 1);
    }

    void replaceByCopy_keepsTargetWhenCopyFails()
    {
        QTemporaryDir dir;
        QFile target(dir.filePath("target"));
        QVERIFY(target.open(QIODevice::WriteOnly));
        target.write("old");
        target.close();
        QVERIFY(!pictureviewer::replaceByCopy(dir.filePath("missing"), target.fileName()));
        QVERIFY(target.open(QIODevice::ReadOnly));
        QCOMPARE(target.readAll(), QByteArray("old"));
        target.close();
        QVERIFY(QFile::copy(target.fileName(), dir.filePath("source")));
        QVERIFY(pictureviewer::replaceByCopy(dir.filePath("source"), target.fileName()));
        QCOMPARE(QDir(dir.path()).entryList(QDir::Files).size(), 2);
    }

    void safeImage_rejectsUseBomb()
    {
        QByteArray svg = "<svg><g id=\"l0\"><rect/></g>";
        for (int i = 1; i <= 30; ++i) {
            const QByteArray previous = "<use href=\"#l" + QByteArray::number(i - 1) + "\"/>";
            svg += "<g id=\"l" + QByteArray::number(i) + "\">" + previous + previous + "</g>";
        }
        QVERIFY(pictureviewer::withoutExternalReferences(svg + "</svg>").isEmpty());
        QVERIFY(!pictureviewer::withoutExternalReferences(
                     "<svg><rect id=\"r\"/><use href=\"#r\"/></svg>").isEmpty());
    }

    // Dřív kvadratické (minuty) nebo nekonečné.
    void hostileInput_finishesQuickly()
    {
        QElapsedTimer timer;
        timer.start();
        textdoc::limitTableNesting(QStringLiteral("<a").repeated(100000), 8);
        const QString deep = textdoc::limitTableNesting(QStringLiteral("<ul>").repeated(1000), 8);
        QCOMPARE(deep.count(QStringLiteral("<ul>")), 40);

        // MSG s řetězem sektorů, který ukazuje sám na sebe za konec souboru.
        QByteArray msg = makeMsg();
        const quint32 fatSector = qFromLittleEndian<quint32>(msg.constData() + 76);
        const qsizetype fat = (qsizetype(fatSector) + 1) * 512;
        qToLittleEndian<quint32>(100, msg.data() + fat + 100 * 4);
        qToLittleEndian<quint32>(100, msg.data() + 48);   // adresář začíná v něm
        mail::parseMsg(msg);
        QVERIFY2(timer.elapsed() < 5000, qPrintable(QString::number(timer.elapsed())));
    }

    void safeImage_dropsExternalSvgReferences()
    {
        const QByteArray png = QByteArray("\x89PNG....").toBase64();
        const QByteArray svg = "<svg xmlns=\"http://www.w3.org/2000/svg\" "
                               "xmlns:xlink=\"http://www.w3.org/1999/xlink\">"
                               "<image xlink:href=\"/etc/secret.png\"/><image href=\"../up.png\"/>"
                               "<image href=\"data:image/png;base64," + QByteArray("<svg/>").toBase64() + "\"/>"
                               "<image id=\"ok\" href=\"data:image/png;base64," + png + "\"/>"
                               "<use xlink:href=\"#ok\"/><text>text</text></svg>";
        const QByteArray cleaned = pictureviewer::withoutExternalReferences(svg);
        QVERIFY(!cleaned.contains("secret"));
        QVERIFY(!cleaned.contains("up.png"));
        QVERIFY(!cleaned.contains(QByteArray("<svg/>").toBase64()));
        QVERIFY(cleaned.contains(png));
        QVERIFY(cleaned.contains("xlink:href=\"#ok\""));
        QVERIFY(cleaned.contains("<text>text</text>"));
        QVERIFY(pictureviewer::withoutExternalReferences("<svg><").isEmpty());
    }

    void profileManager_rejectsNamesSharingDirectory()
    {
        QTemporaryDir dir;
        ProfileManager mgr(dir.path());
        QVERIFY(mgr.createProfile(QStringLiteral("Prace"), false));
        QVERIFY(!mgr.createProfile(QStringLiteral("PRACE"), false));
        QVERIFY(!mgr.duplicateProfile(QStringLiteral("Prace"), QStringLiteral("prace")));
        QVERIFY(mgr.createProfile(QStringLiteral("Jiny"), false));
        QVERIFY(!mgr.renameProfile(QStringLiteral("Jiny"), QStringLiteral("prAce")));
        QVERIFY(mgr.renameProfile(QStringLiteral("Prace"), QStringLiteral("prace")));
    }

    void profileManager_acceptsNormalNames()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        ProfileManager mgr(dir.path());

        QVERIFY(mgr.nameIsValid(QStringLiteral("Výchozí")));
        QVERIFY(mgr.nameIsValid(QStringLiteral("Práce 2024")));
        QVERIFY(mgr.nameIsValid(QStringLiteral("foto.zaloha")));   // tečka uvnitř je v pořádku
    }

    void profileManager_createProfileRejectsDotName()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        ProfileManager mgr(dir.path());

        QVERIFY(!mgr.createProfile(QStringLiteral("..")));
        QVERIFY(!mgr.profiles().contains(QStringLiteral("..")));
    }

    void profileManager_deleteKeepsConfigDirIntact()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        ProfileManager mgr(dir.path());

        QVERIFY(mgr.createProfile(QStringLiteral("Druhy")));
        const QString firstDir = mgr.profileDir(mgr.profiles().first());
        QVERIFY(mgr.deleteProfile(QStringLiteral("Druhy")));

        // Adresář profilů i zbylý profil musí přežít.
        QVERIFY(QDir(firstDir).exists());
        QVERIFY(QFile::exists(dir.path() + QStringLiteral("/profiles.ini")));
    }

    // Obrana do hloubky: název ".." se do profiles.ini může dostat i jinudy než
    // přes nameIsValid() (soubor z verze před opravou, ruční editace). Mazání
    // takového profilu nesmí sáhnout mimo adresář profilů.
    void profileManager_deleteRefusesEscapingPath()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        // Podstrčit profiles.ini se škodlivým názvem ještě před vytvořením
        // ProfileManageru (ten si ho v konstruktoru načte).
        {
            QSettings ini(dir.path() + QStringLiteral("/profiles.ini"), QSettings::IniFormat);
            ini.setValue(QStringLiteral("General/active"), QStringLiteral("Výchozí"));
            ini.setValue(QStringLiteral("Profiles/names"),
                         QStringList{QStringLiteral("Výchozí"), QStringLiteral("..")});
            ini.sync();
        }

        // Značka uvnitř adresáře profilů, kterou by removeRecursively("<profiles>/..")
        // smazala spolu s celou konfigurací.
        const QString profilesDir = dir.path() + QStringLiteral("/profiles");
        QDir().mkpath(profilesDir);
        const QString canary = profilesDir + QStringLiteral("/canary.txt");
        QVERIFY(writeFileOfSize(canary, 1));

        ProfileManager mgr(dir.path());
        QVERIFY(!mgr.deleteProfile(QStringLiteral("..")));
        QVERIFY(QFile::exists(canary));
        QVERIFY(QFile::exists(dir.path() + QStringLiteral("/profiles.ini")));
    }

    void profileManager_cannotDeleteLastProfile()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        ProfileManager mgr(dir.path());

        QCOMPARE(mgr.profiles().size(), 1);
        QVERIFY(!mgr.deleteProfile(mgr.profiles().first()));
        QCOMPARE(mgr.profiles().size(), 1);
    }

    // ── UpdateChecker ────────────────────────────────────────────────────────
    void updateChecker_versionComparison()
    {
        QVERIFY(UpdateChecker::isNewerVersion("0.16", "0.15"));
        QVERIFY(UpdateChecker::isNewerVersion("1.0", "0.99"));
        QVERIFY(UpdateChecker::isNewerVersion("0.15.1", "0.15"));

        QVERIFY(!UpdateChecker::isNewerVersion("0.15", "0.15"));
        QVERIFY(!UpdateChecker::isNewerVersion("0.14", "0.15"));   // downgrade
        QVERIFY(!UpdateChecker::isNewerVersion("0.15", "0.15.0")); // normalizace

        // Neparsovatelné verze nikdy nesmí vést k nabídce instalace.
        QVERIFY(!UpdateChecker::isNewerVersion("", "0.15"));
        QVERIFY(!UpdateChecker::isNewerVersion("abc", "0.15"));
        QVERIFY(!UpdateChecker::isNewerVersion("0.16", ""));
    }

    void updateChecker_allowedHosts()
    {
        QVERIFY(UpdateChecker::isAllowedHost(QUrl("https://api.github.com/repos/x")));
        QVERIFY(UpdateChecker::isAllowedHost(QUrl("https://github.com/x/releases")));
        QVERIFY(UpdateChecker::isAllowedHost(QUrl("https://objects.githubusercontent.com/a")));
        QVERIFY(UpdateChecker::isAllowedHost(QUrl("https://API.GitHub.com/x")));   // case-insensitive

        // Jen HTTPS.
        QVERIFY(!UpdateChecker::isAllowedHost(QUrl("http://github.com/x")));
        // Cizí host ani jeho podvržené varianty.
        QVERIFY(!UpdateChecker::isAllowedHost(QUrl("https://evil.com/x")));
        QVERIFY(!UpdateChecker::isAllowedHost(QUrl("https://github.com.evil.com/x")));
        QVERIFY(!UpdateChecker::isAllowedHost(QUrl("https://notgithub.com/x")));
    }

    void updateChecker_installerNameRejectsPathTraversal()
    {
        // Název jde z JSON odpovědi API přímo do cesty v dočasné složce.
        QVERIFY(UpdateChecker::isSafeInstallerName("PictureViewer-0.28-setup.exe"));
        QVERIFY(UpdateChecker::isSafeInstallerName("setup.EXE"));

        QVERIFY(!UpdateChecker::isSafeInstallerName("../evil.exe"));
        QVERIFY(!UpdateChecker::isSafeInstallerName("..\\..\\evil.exe"));
        QVERIFY(!UpdateChecker::isSafeInstallerName("/etc/evil.exe"));
        QVERIFY(!UpdateChecker::isSafeInstallerName("C:\\Windows\\evil.exe"));
        QVERIFY(!UpdateChecker::isSafeInstallerName("sub/dir/setup.exe"));
        QVERIFY(!UpdateChecker::isSafeInstallerName("setup.exe.zip"));   // jiná přípona
        QVERIFY(!UpdateChecker::isSafeInstallerName(""));
        QVERIFY(!UpdateChecker::isSafeInstallerName(QString(200, QLatin1Char('a')) + ".exe"));
    }

    // ── Matice „druh obsahu × stav akcí" ────────────────────────────────────
    //
    // Pokrývá celou tabulku, kvůli které modul vznikl. Každý případ tu je
    // proto, že v aplikaci reálně nastával a choval se špatně — komentáře
    // říkají který.

    void actionStates_noContent_everythingOff()
    {
        using namespace pictureviewer::contentstate;
        ContentStatus st;   // None, žádný soubor, prázdný seznam
        const ActionStates s = deriveActionStates(st);

        QVERIFY(!s.previous); QVERIFY(!s.next); QVERIFY(!s.slideshow);
        QVERIFY(!s.rotate);   QVERIFY(!s.crop);
        QVERIFY(!s.save);     QVERIFY(!s.saveAs);
        QVERIFY(!s.deleteFile); QVERIFY(!s.rename);
        QVERIFY(!s.moveToFolder); QVERIFY(!s.labels);
        QVERIFY(!s.pdfToolbar);  QVERIFY(!s.fitControls);
    }

    void actionStates_image_allowsEditAndFileOps()
    {
        using namespace pictureviewer::contentstate;
        ContentStatus st;
        st.kind = ContentKind::Image;
        st.hasCurrentFile = true;
        st.hasFiles = true;
        const ActionStates s = deriveActionStates(st);

        QVERIFY(s.rotate); QVERIFY(s.crop); QVERIFY(s.saveAs);
        QVERIFY(!s.save);                       // zatím neupravený
        QVERIFY(s.deleteFile); QVERIFY(s.rename);
        QVERIFY(s.moveToFolder); QVERIFY(s.labels);
        QVERIFY(s.previous); QVERIFY(s.next); QVERIFY(s.slideshow);
        QVERIFY(!s.pdfToolbar); QVERIFY(s.fitControls);

        st.modified = true;
        QVERIFY(deriveActionStates(st).save);   // po úpravě jde přepsat originál
    }

    void actionStates_animatedGif_noEditing()
    {
        using namespace pictureviewer::contentstate;
        ContentStatus st;
        st.kind = ContentKind::AnimatedGif;
        st.hasCurrentFile = true;
        st.hasFiles = true;
        st.modified = true;   // i kdyby se příznak omylem nastavil
        const ActionStates s = deriveActionStates(st);

        // Otočení ani ořez u animace neprojdou (QMovie přemaluje další snímek),
        // takže tlačítka nesmí být aktivní — a hlavně NESMÍ jít uložit:
        // Uložit zapisuje JPEG pod původní příponou, takže by animaci zničilo.
        QVERIFY(!s.rotate); QVERIFY(!s.crop);
        QVERIFY(!s.save);   QVERIFY(!s.saveAs);
        // Soubor jako takový se ale normálně smaže/přejmenuje/oštítkuje.
        QVERIFY(s.deleteFile); QVERIFY(s.rename);
        QVERIFY(s.moveToFolder); QVERIFY(s.labels);
        QVERIFY(s.fitControls);
    }

    void actionStates_pdf_noEditingNoSave()
    {
        using namespace pictureviewer::contentstate;
        ContentStatus st;
        st.kind = ContentKind::Pdf;
        st.hasCurrentFile = true;
        st.hasFiles = true;
        st.modified = true;
        const ActionStates s = deriveActionStates(st);

        // Otočení dokumentu nejde — re-render při zoomu by ho zahodil.
        QVERIFY(!s.rotate);
        // Ořez ANO: výsledkem je samostatný obrázek (Capture), ne upravené PDF
        // — viz ImageView::applyCropFromViewport() a případ pro Capture níž.
        QVERIFY(s.crop);
        // Samotný dokument se ale uložit jako obrázek nedá.
        QVERIFY(!s.save);   QVERIFY(!s.saveAs);
        QVERIFY(s.pdfToolbar);
        QVERIFY(!s.fitControls);   // zoom v % u PDF nic neznamená
        QVERIFY(s.deleteFile); QVERIFY(s.rename);
    }

    // Ořez stránky PDF přejde na Capture — teprve tam se z něj stane plnohodnotný
    // obrázek, který jde otočit i uložit. Sled stavů, ne jeden stav.
    void actionStates_pdfCropBecomesEditableCapture()
    {
        using namespace pictureviewer::contentstate;
        ContentStatus pdf;
        pdf.kind = ContentKind::Pdf;
        pdf.hasCurrentFile = true;
        pdf.hasFiles = true;
        QVERIFY(deriveActionStates(pdf).crop);        // ořez je dostupný…
        QVERIFY(!deriveActionStates(pdf).saveAs);     // …ale dokument sám ne

        ContentStatus cropped = pdf;
        cropped.kind = ContentKind::Capture;          // po ořezu
        cropped.modified = true;
        const ActionStates s = deriveActionStates(cropped);

        QVERIFY(s.rotate);          // výřez už jde otočit
        QVERIFY(s.crop);            // i znovu oříznout
        QVERIFY(s.saveAs);          // a uložit jako nový obrázek
        QVERIFY(!s.pdfToolbar);     // dokument je uvolněný
        QVERIFY(s.fitControls);
        QVERIFY(!s.save);           // originální PDF se přepsat nesmí
        QVERIFY(!s.deleteFile);     // ani smazat/přejmenovat pod výřezem
    }

    void actionStates_video_copyOnlyNoEditing()
    {
        using namespace pictureviewer::contentstate;
        ContentStatus st;
        st.kind = ContentKind::Video;
        st.hasCurrentFile = true;
        st.hasFiles = true;
        const ActionStates s = deriveActionStates(st);

        QVERIFY(!s.rotate); QVERIFY(!s.crop);
        QVERIFY(!s.save);            // není co přepisovat
        QVERIFY(s.saveAs);           // kopie souboru pod novým názvem
        QVERIFY(!s.pdfToolbar); QVERIFY(!s.fitControls);
        QVERIFY(s.deleteFile); QVERIFY(s.rename);   // fungují i za přehrávání
    }

    void actionStates_capture_neverTouchesTheFileUnderneath()
    {
        using namespace pictureviewer::contentstate;
        ContentStatus st;
        st.kind = ContentKind::Capture;
        st.hasCurrentFile = true;   // index dál ukazuje na soubor pod snímkem
        st.hasFiles = true;
        st.modified = true;
        const ActionStates s = deriveActionStates(st);

        // Jádro chyby, kvůli které modul vznikl: snímek obrazovky pořízený nad
        // videem/obrázkem nechává m_currentIndex na PŮVODNÍM souboru. Mazání,
        // přejmenování, přesun ani štítky se ho nesmí dotknout — uživatel ten
        // soubor nevidí a u mazání je zásah nevratný.
        QVERIFY(!s.deleteFile); QVERIFY(!s.rename);
        QVERIFY(!s.moveToFolder); QVERIFY(!s.labels);
        // Uložit (přepsat originál) taky ne — přepsalo by cizí soubor.
        QVERIFY(!s.save);
        // Uložit jako naopak ANO, to je jediná cesta, jak snímek zachovat.
        QVERIFY(s.saveAs);
        QVERIFY(s.rotate); QVERIFY(s.crop);   // snímek je statický rastr
        QVERIFY(!s.pdfToolbar); QVERIFY(s.fitControls);
    }

    void actionStates_captureWithoutFolder_stillSaveable()
    {
        using namespace pictureviewer::contentstate;
        ContentStatus st;
        st.kind = ContentKind::Capture;
        st.hasCurrentFile = false;   // hned po startu, žádná složka
        st.hasFiles = false;
        const ActionStates s = deriveActionStates(st);

        // Dřív se Uložit jako řídilo platností indexu, takže snímek pořízený
        // bez otevřené složky nešel uložit vůbec.
        QVERIFY(s.saveAs);
        QVERIFY(!s.deleteFile); QVERIFY(!s.rename);
        QVERIFY(!s.previous); QVERIFY(!s.next);
    }

    void actionStates_browsingLocked_disablesNavigationAndFileOps()
    {
        using namespace pictureviewer::contentstate;
        ContentStatus st;
        st.kind = ContentKind::Video;
        st.hasCurrentFile = true;
        st.hasFiles = true;
        st.browsingLocked = true;   // video spuštěné klávesou G
        const ActionStates s = deriveActionStates(st);

        QVERIFY(!s.previous); QVERIFY(!s.next); QVERIFY(!s.slideshow);
        QVERIFY(!s.deleteFile); QVERIFY(!s.rename); QVERIFY(!s.moveToFolder);
        QVERIFY(s.saveAs);   // uložení kopie zamčení procházení nevadí
    }

    void actionStates_emptyFolder_noStaleButtons()
    {
        using namespace pictureviewer::contentstate;
        ContentStatus st;
        st.kind = ContentKind::None;
        st.hasCurrentFile = false;
        st.hasFiles = false;
        st.modified = true;   // zbytek po předchozím obsahu
        const ActionStates s = deriveActionStates(st);

        // Přechod do prázdné složky dřív stav tlačítek vůbec nepřepočítal —
        // Uložit jako zůstalo aktivní jako mrtvé tlačítko a PDF toolbar visel.
        QVERIFY(!s.save); QVERIFY(!s.saveAs);
        QVERIFY(!s.pdfToolbar); QVERIFY(!s.fitControls);
        QVERIFY(!s.deleteFile); QVERIFY(!s.rename);
    }

    // Uložit (přepsat originál) smí být aktivní JEN u upraveného obrázku ze
    // složky — pro každý jiný druh obsahu je to buď nemožné, nebo destruktivní.
    void actionStates_saveOverwriteOnlyForModifiedImage()
    {
        using namespace pictureviewer::contentstate;
        const ContentKind kinds[] = {
            ContentKind::None, ContentKind::Image, ContentKind::AnimatedGif,
            ContentKind::Pdf,  ContentKind::Video, ContentKind::Capture,
            ContentKind::Document,
        };
        for (ContentKind kind : kinds) {
            ContentStatus st;
            st.kind = kind;
            st.hasCurrentFile = true;
            st.hasFiles = true;
            st.modified = true;
            const bool expected = (kind == ContentKind::Image);
            QCOMPARE(deriveActionStates(st).save, expected);
        }
    }
    // ── ImageCatalog: postupné načítání složky ───────────────────────────────
    void catalogStreaming_deliversBatchesAndReturnsSortedList()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        for (const char *name : {"img2.jpg", "img10.jpg", "img1.jpg", "note.txt", "clip.mp4", "doc.pdf"}) {
            QVERIFY(writeFileOfSize(dir.filePath(QString::fromLatin1(name)), 1));
        }

        ImageCatalog catalog;
        QStringList streamed;
        int batches = 0;
        const QStringList result = catalog.loadFolderStreaming(
            dir.path(), /*pdf*/ true, /*asc*/ true, /*images*/ true, /*videos*/ true,
            [] { return false; },
            [&](const QStringList &batch) {
                QVERIFY(batch.size() <= 2);   // maxBatch
                streamed += batch;
                ++batches;
            },
            /*maxBatch*/ 2, /*flushMs*/ 1000000);

        // Dávky dohromady = všechny podporované soubory (bez note.txt)…
        QCOMPARE(streamed.size(), 5);
        QVERIFY(batches >= 3);
        // …a výsledek je přirozeně seřazený stejně jako u loadFolder().
        QCOMPARE(result, catalog.loadFolder(dir.path(), true, SortKey::Name, true, true, true));
        QCOMPARE(QFileInfo(result.first()).fileName(), QStringLiteral("clip.mp4"));
        QVERIFY(result.indexOf(dir.filePath("img2.jpg")) < result.indexOf(dir.filePath("img10.jpg")));
    }

    // ── Výpis složky s metadaty (getattrlistbulk / záloha) ───────────────────
    static QMap<QString, QPair<qint64, qint64>> listBulk(const QString &dir, bool disableBulk)
    {
        setBulkListingDisabledForTesting(disableBulk);
        QMap<QString, QPair<qint64, qint64>> files;   // jméno → (velikost, mtime)
        const bool ok = listFilesBulk(dir, [&](const ListedFile &f) {
            files.insert(f.name, {f.size, f.mtimeSecs});
            return true;
        });
        setBulkListingDisabledForTesting(false);
        if (!ok) {
            files.insert(QStringLiteral("!failed"), {});
        }
        return files;
    }

    void bulkLister_matchesFallbackListing()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(writeFileOfSize(dir.filePath("a.jpg"), 123));
        QVERIFY(writeFileOfSize(dir.filePath("Ž ěščř.png"), 4567));
        QVERIFY(writeFileOfSize(dir.filePath("empty.gif"), 0));
#ifdef Q_OS_MACOS   // příznak "hidden" (chflags) skrývá soubor i bez tečky
        QVERIFY(writeFileOfSize(dir.filePath("flagged.jpg"), 10));
        QVERIFY(::chflags(QFile::encodeName(dir.filePath("flagged.jpg")).constData(), UF_HIDDEN) == 0);
#endif
#ifndef Q_OS_WIN   // na Windows tečka na začátku názvu soubor neskrývá
        QVERIFY(writeFileOfSize(dir.filePath(".hidden.jpg"), 10));   // skryté se vynechávají
#endif
        QVERIFY(QDir(dir.path()).mkdir("subdir"));
        QVERIFY(writeFileOfSize(dir.filePath("subdir/inner.jpg"), 10));
#ifndef Q_OS_WIN   // na Windows QFile::link vyrábí .lnk zástupce, ne symbolické odkazy
        QVERIFY(QFile::link(dir.filePath("a.jpg"), dir.filePath("link.jpg")));        // odkaz na soubor
        QVERIFY(QFile::link(dir.filePath("subdir"), dir.filePath("dirlink")));        // odkaz na složku
#endif

        const auto bulk = listBulk(dir.path(), false);
        const auto fallback = listBulk(dir.path(), true);
        QCOMPARE(bulk, fallback);
        QVERIFY(bulk.contains("a.jpg"));
#ifndef Q_OS_WIN
        QVERIFY(bulk.contains("link.jpg"));
        QVERIFY(!bulk.contains("dirlink"));
#endif
        QVERIFY(!bulk.contains("subdir"));
#ifndef Q_OS_WIN
        QVERIFY(!bulk.contains(".hidden.jpg"));
#endif
#ifdef Q_OS_MACOS
        QVERIFY(!bulk.contains("flagged.jpg"));
#endif
        QCOMPARE(bulk.value("a.jpg").first, qint64(123));
        QCOMPARE(bulk.value("Ž ěščř.png").first, qint64(4567));
        QCOMPARE(bulk.value("empty.gif").first, qint64(0));
        QCOMPARE(bulk.value("a.jpg").second, QFileInfo(dir.filePath("a.jpg")).lastModified().toSecsSinceEpoch());
    }

    void bulkLister_stopsWhenCallbackReturnsFalse()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        for (int i = 0; i < 20; ++i) {
            QVERIFY(writeFileOfSize(dir.filePath(QStringLiteral("f%1.jpg").arg(i)), 1));
        }
        int seen = 0;
        QVERIFY(listFilesBulk(dir.path(), [&](const ListedFile &) { return ++seen < 3; }));
        QCOMPARE(seen, 3);
    }

    void bulkLister_missingDirectoryFails()
    {
        QVERIFY(!listFilesBulk(QStringLiteral("/nonexistent/dir/xyz"), [](const ListedFile &) { return true; }));
    }

    void catalog_fillsStampsFromTheListing()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(writeFileOfSize(dir.filePath("a.jpg"), 321));
        QVERIFY(writeFileOfSize(dir.filePath("b.png"), 654));
        QVERIFY(writeFileOfSize(dir.filePath("note.txt"), 9));

        ImageCatalog catalog;
        FileStampIndex streamed;
        catalog.loadFolderStreaming(dir.path(), false, true, true, false,
                                    [] { return false; }, {}, 500, 300, &streamed);
        FileStampIndex oneShot;
        catalog.loadFolder(dir.path(), false, SortKey::Date, true, true, false, &oneShot);

        for (const FileStampIndex *index : {&streamed, &oneShot}) {
            FileStamp stamp;
            QVERIFY(index->get(dir.filePath("a.jpg"), &stamp));
            QCOMPARE(stamp.size, qint64(321));
            QCOMPARE(stamp.mtimeSecs, QFileInfo(dir.filePath("a.jpg")).lastModified().toSecsSinceEpoch());
            QVERIFY(index->get(dir.filePath("b.png"), &stamp));
            QCOMPARE(stamp.size, qint64(654));
            QVERIFY(!index->get(dir.filePath("note.txt"), &stamp));   // nepodporovaný typ
        }
    }

    void fileStampIndex_resolveFallsBackToStat()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("a.bin");
        QVERIFY(writeFileOfSize(path, 77));

        auto index = QSharedPointer<FileStampIndex>::create();
        QCOMPARE(FileStampIndex::resolve(index, path).size, qint64(77));   // není v indexu → stat
        QCOMPARE(FileStampIndex::resolve({}, path).size, qint64(77));      // bez indexu → stat

        index->set(path, {5, 6});
        QCOMPARE(FileStampIndex::resolve(index, path).size, qint64(6));    // z indexu, bez stat
        index->remove(path);
        QCOMPARE(FileStampIndex::resolve(index, path).size, qint64(77));
    }

    // ── EXIF miniatura z JPEG ────────────────────────────────────────────────
    // Hrubé určení barvy kvadrantu (JPEG barvy mírně posouvá).
    static QString colorName(const QColor &c)
    {
        const bool r = c.red() > 128, g = c.green() > 128, b = c.blue() > 128;
        if (r && g) return "yellow";
        if (r) return "red";
        if (g) return "green";
        if (b) return "blue";
        return "other";
    }
    static QStringList cornerColors(const QImage &img)
    {
        const int w = img.width(), h = img.height();
        return {colorName(img.pixelColor(w / 8, h / 8)), colorName(img.pixelColor(w - 1 - w / 8, h / 8)),
                colorName(img.pixelColor(w / 8, h - 1 - h / 8)), colorName(img.pixelColor(w - 1 - w / 8, h - 1 - h / 8))};
    }

    // Miniatura se otočí stejně jako hlavní snímek při čtení přes Qt (všech 8 orientací).
    void exifThumbnail_orientationMatchesQtForAllValues()
    {
        for (int orientation = 1; orientation <= 8; ++orientation) {
            const QByteArray bytes = jpegWithExifThumb(quadrantImage(640, 480), quadrantImage(200, 150), orientation);

            QBuffer mainBuffer;
            mainBuffer.setData(bytes);
            mainBuffer.open(QIODevice::ReadOnly);
            QImageReader reader(&mainBuffer);
            reader.setAutoTransform(true);
            const QImage expected = reader.read();
            QVERIFY2(!expected.isNull(), qPrintable(QString("orientace %1").arg(orientation)));

            const QImage thumb = extractExifThumbnail(bytes);
            QVERIFY2(!thumb.isNull(), qPrintable(QString("orientace %1").arg(orientation)));
            QCOMPARE(thumb.size() == QSize(200, 150), expected.size() == QSize(640, 480));   // stejné prohození stran
            QCOMPARE(cornerColors(thumb), cornerColors(expected));
        }
    }

    // Řada fotoaparátů ukládá EXIF big-endian ("MM") — dřív se testovala jen "II".
    void exifThumbnail_bigEndianMatchesLittleEndian()
    {
        for (int orientation : {1, 3, 6, 8}) {
            const QImage little = extractExifThumbnail(
                jpegWithExifThumb(quadrantImage(640, 480), quadrantImage(200, 150), orientation, false));
            const QImage big = extractExifThumbnail(
                jpegWithExifThumb(quadrantImage(640, 480), quadrantImage(200, 150), orientation, true));
            QVERIFY2(!big.isNull(), qPrintable(QString("orientace %1").arg(orientation)));
            QCOMPARE(big.size(), little.size());
            QCOMPARE(cornerColors(big), cornerColors(little));
        }
    }

    void exifThumbnail_rejectsUnusableThumbnails()
    {
        // příliš malá
        QVERIFY(extractExifThumbnail(jpegWithExifThumb(quadrantImage(640, 480), quadrantImage(100, 75), 1)).isNull());
        // jiný poměr stran než hlavní snímek (zastaralá po ořezu)
        QVERIFY(extractExifThumbnail(jpegWithExifThumb(quadrantImage(640, 480), quadrantImage(200, 200), 1)).isNull());
        // JPEG bez EXIF
        QVERIFY(extractExifThumbnail(jpegBytes(quadrantImage(640, 480))).isNull());
        // není JPEG / prázdné
        QVERIFY(extractExifThumbnail(QByteArray("GIF89a....")).isNull());
        QVERIFY(extractExifThumbnail({}).isNull());
    }

    // Poškozená/useknutá hlavička nesmí číst mimo buffer ani spadnout.
    void exifThumbnail_truncatedOrCorruptInputIsSafe()
    {
        const QByteArray good = jpegWithExifThumb(quadrantImage(640, 480), quadrantImage(200, 150), 6);
        for (qsizetype len = 0; len < 400 && len < good.size(); ++len) {
            extractExifThumbnail(good.left(len));   // jen nesmí spadnout
        }
        for (qsizetype i = 0; i < 400; i += 3) {     // zkažené bajty v hlavičce
            QByteArray broken = good;
            broken[i] = char(broken[i] ^ 0xFF);
            extractExifThumbnail(broken);
        }
        QVERIFY(!extractExifThumbnail(good).isNull());
    }

    // ── Diagnostický log ─────────────────────────────────────────────────────
    void diagLog_isInertUntilStarted()
    {
        QVERIFY(!diag::active());
        diag::log(QStringLiteral("nikdo neposlouchá"));   // nesmí spadnout ani nic vytvořit
        { diag::ScopedTimer t(QStringLiteral("nic")); }
        QVERIFY(diag::logFilePath().isEmpty());
    }

    void diagLog_writesOwnFileAndKeepsOnlyNewestOnes()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        for (int i = 1; i <= 5; ++i) {   // staré logy z dřívějších běhů
            QVERIFY(writeFileOfSize(dir.filePath(QStringLiteral("pictureviewer-2020010%1-000000-1.log").arg(i)), 10));
        }
        QVERIFY(writeFileOfSize(dir.filePath("jiny-soubor.txt"), 10));   // cizí soubory se nemažou

        diag::start(dir.path(), /*keepFiles*/ 3);
        QVERIFY(diag::active());
        diag::markFolderStart(QStringLiteral("/nejaka/slozka"));
        diag::log(QStringLiteral("první zpráva"));
        { diag::ScopedTimer slow(QStringLiteral("dlouhá věc"), 0); }
        { diag::ScopedTimer fast(QStringLiteral("rychlá věc"), 100000); }   // pod prahem — nezapíše se
        const QString logPath = diag::logFilePath();
        diag::stop();
        QVERIFY(!diag::active());
        diag::log(QStringLiteral("po stopu"));   // ignoruje se

        QFile file(logPath);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QString content = QString::fromUtf8(file.readAll());
        QVERIFY(content.contains("OTEVÍRÁM SLOŽKU: /nejaka/slozka"));
        QVERIFY(content.contains("první zpráva"));
        QVERIFY(content.contains("dlouhá věc:"));
        QVERIFY(!content.contains("rychlá věc"));
        QVERIFY(!content.contains("po stopu"));

        const QStringList logs = QDir(dir.path()).entryList({"pictureviewer-*.log"}, QDir::Files, QDir::Name);
        QCOMPARE(logs.size(), 3);                           // 2 nejnovější staré + nový
        QVERIFY(!logs.contains("pictureviewer-20200101-000000-1.log"));
        QVERIFY(QFile::exists(dir.filePath("jiny-soubor.txt")));

        // Další start (např. druhý proces ve stejné vteřině) log prvního nepřepíše.
        diag::start(dir.path(), 3);
        diag::log(QStringLiteral("druhá zpráva"));
        diag::stop();
        QFile again(logPath);
        QVERIFY(again.open(QIODevice::ReadOnly));
        const QString after = QString::fromUtf8(again.readAll());
        QVERIFY(after.contains("první zpráva"));
        QVERIFY(after.contains("druhá zpráva"));
    }

    // ── Obrázek se ještě načítá (jen náhled) ─────────────────────────────────
    // Úpravy a uložení nad 192px náhledem by přepsaly originál miniaturou.
    void contentState_loadingImageBlocksEditAndSave()
    {
        using namespace pictureviewer::contentstate;
        ContentStatus st;
        st.kind = ContentKind::Image;
        st.hasCurrentFile = true;
        st.hasFiles = true;
        st.modified = true;

        QVERIFY(deriveActionStates(st).rotate);   // bez načítání vše jako dřív
        QVERIFY(deriveActionStates(st).crop);
        QVERIFY(deriveActionStates(st).save);
        QVERIFY(deriveActionStates(st).saveAs);

        st.contentLoading = true;
        const ActionStates s = deriveActionStates(st);
        QVERIFY(!s.rotate);
        QVERIFY(!s.crop);
        QVERIFY(!s.save);
        QVERIFY(!s.saveAs);
        QVERIFY(s.deleteFile);      // akce nad souborem a procházení zůstávají
        QVERIFY(s.next);

        // Ani teprve čtené PDF nejde ořezat — vidět je jen zástupný obrázek.
        st.kind = ContentKind::Pdf;
        QVERIFY(!deriveActionStates(st).crop);
        st.contentLoading = false;
        QVERIFY(deriveActionStates(st).crop);
    }

    // ── Formát a atomický zápis obrázku ──────────────────────────────────────
    void imageResize_sizeMath()
    {
        QCOMPARE(sizeForPercent(QSize(4000, 3000), 50), QSize(2000, 1500));
        QCOMPARE(sizeForPercent(QSize(10, 10), 1), QSize(1, 1));   // nikdy 0
        QCOMPARE(proportionalSide(4000, 3000, 2000), 1500);
        QCOMPARE(proportionalSide(3000, 4000, 1500), 2000);
        QVERIFY(isResizeTargetAllowed(QSize(12000, 12000)));
        QVERIFY(!isResizeTargetAllowed(QSize(13000, 13000)));      // přes 150 Mpx
        QVERIFY(!isResizeTargetAllowed(QSize(32001, 1)));
        QVERIFY(!isResizeTargetAllowed(QSize(0, 10)));
    }

    void imageResize_resizesAndFlattensAlpha()
    {
        QImage src(40, 20, QImage::Format_ARGB32);
        src.fill(Qt::transparent);
        QCOMPARE(resizedImage(src, QSize(20, 10)).size(), QSize(20, 10));
        const QImage flat = flattenedOnWhite(src);
        QVERIFY(!flat.hasAlphaChannel());
        QCOMPARE(flat.pixelColor(5, 5), QColor(Qt::white));
        QVERIFY(!flattenedOnWhite(QImage(4, 4, QImage::Format_RGB32)).hasAlphaChannel());
    }

    void imageResize_outputFormatsAreWritable()
    {
        const QList<OutputFormat> formats = writableOutputFormats();
        QVERIFY(!formats.isEmpty());
        QCOMPARE(formats.first().suffix, QStringLiteral("jpg"));
        QCOMPARE(canonicalSuffix(QStringLiteral("JPEG")), QStringLiteral("jpg"));
        QCOMPARE(canonicalSuffix(QStringLiteral("tiff")), QStringLiteral("tif"));
        QVERIFY(contentstate::deriveActionStates({contentstate::ContentKind::Image, false, true, true}).resize);
        QVERIFY(!contentstate::deriveActionStates({contentstate::ContentKind::Video, false, true, true}).resize);
        QVERIFY(!contentstate::deriveActionStates({contentstate::ContentKind::Pdf, false, true, true}).resize);
    }

    void imageSaveFormat_followsTheSuffix()
    {
        QCOMPARE(writableFormatForPath("/a/b.jpg"), QByteArray("jpeg"));
        QCOMPARE(writableFormatForPath("/a/B.JPEG"), QByteArray("jpeg"));
        QCOMPARE(writableFormatForPath("/a/b.png"), QByteArray("png"));
        QCOMPARE(writableFormatForPath("/a/b.PNG"), QByteArray("png"));
        QVERIFY(writableFormatForPath("/a/b.xyz").isEmpty());    // zapsat neumí → originál se nepřepíše
        QVERIFY(writableFormatForPath("/a/b.gif").isEmpty());
        QVERIFY(writableFormatForPath("/a/bez_pripony").isEmpty());
    }

    void imageSaveFormat_pngIsReallyPng()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QImage img(8, 8, QImage::Format_ARGB32);
        img.fill(QColor(10, 20, 30, 128));   // průhlednost se v JPEG neuchová
        const QString path = dir.filePath("a.png");
        QVERIFY(saveImageAtomically(img, path, writableFormatForPath(path).constData()));

        QFile f(path);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.read(4), QByteArray("\x89PNG"));
        f.close();
        QCOMPARE(QImage(path).pixelColor(0, 0).alpha(), 128);
    }

    void imageSaveFormat_atomicSaveLeavesNoTempAndKeepsOriginalOnFailure()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QImage img(8, 8, QImage::Format_RGB32);
        img.fill(Qt::red);
        const QString path = dir.filePath("a.jpg");
        QVERIFY(saveImageAtomically(img, path, "jpeg", 90));
        QCOMPARE(QDir(dir.path()).entryList(QDir::Files).size(), 1);   // žádný dočasný soubor

        // Neplatný formát: zápis selže a původní soubor zůstane beze změny.
        const qint64 sizeBefore = QFileInfo(path).size();
        QVERIFY(!saveImageAtomically(img, path, "neexistujici-format"));
        QCOMPARE(QFileInfo(path).size(), sizeBefore);
        QCOMPARE(QDir(dir.path()).entryList(QDir::Files).size(), 1);

        // Cesta v neexistující složce.
        QVERIFY(!saveImageAtomically(img, dir.filePath("neni/a.jpg"), "jpeg"));
    }

    // ── Přejmenování: validace názvu, kolize se sebou samým, změna velikosti písmen ──
    void fileNaming_isValidBaseName()
    {
        QVERIFY(filenaming::isValidBaseName("dovolena 2024"));
        QVERIFY(filenaming::isValidBaseName("a.b.c"));
        QVERIFY(filenaming::isValidBaseName("Žluťoučký kůň"));
        QVERIFY(!filenaming::isValidBaseName(""));
        QVERIFY(!filenaming::isValidBaseName("."));
        QVERIFY(!filenaming::isValidBaseName(".."));
        QVERIFY(!filenaming::isValidBaseName("../x"));        // opustilo by složku
        QVERIFY(!filenaming::isValidBaseName("pod/slozka"));
        QVERIFY(!filenaming::isValidBaseName("/tmp/x"));      // absolutní cesta
        QVERIFY(!filenaming::isValidBaseName("a\\b"));
        QVERIFY(!filenaming::isValidBaseName("c:x"));
        QVERIFY(!filenaming::isValidBaseName(QStringLiteral("a\nb")));
    }

    void fileNaming_caseOnlyRenameIsNotACollisionAndWorks()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString from = dir.filePath("photo.jpg");
        QVERIFY(writeFileOfSize(from, 3));
        const QString to = dir.filePath("PHOTO.jpg");

        const QStringList sources{from};
        const QStringList targets{to};
        QVERIFY(filenaming::firstExistingTarget(targets, sources).isEmpty());   // tentýž soubor ≠ kolize

        QVERIFY(filenaming::renameFile(from, to));
        const QStringList names = QDir(dir.path()).entryList(QDir::Files);
        QCOMPARE(names, QStringList{QStringLiteral("PHOTO.jpg")});   // jeden soubor, nové písmo
        QCOMPARE(QFileInfo(to).size(), qint64(3));

        // Skutečná kolize s JINÝM souborem se pořád hlásí.
        QVERIFY(writeFileOfSize(dir.filePath("other.jpg"), 1));
        QCOMPARE(filenaming::firstExistingTarget({dir.filePath("other.jpg")}, {to}), dir.filePath("other.jpg"));
    }

    // ── Výpis složky: chyby se nesmí tvářit jako prázdná složka ──────────────
    void catalogStreaming_unreadableFolderThrowsInsteadOfBeingEmpty()
    {
#ifndef Q_OS_WIN
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(writeFileOfSize(dir.filePath("a.jpg"), 1));
        QFile::setPermissions(dir.path(), QFileDevice::Permissions{});   // žádná práva
        const auto restore = qScopeGuard([&] {
            QFile::setPermissions(dir.path(), QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        });
        if (QFile(dir.path()).isReadable()) {
            QSKIP("proces ignoruje práva (např. root)");
        }
        ImageCatalog catalog;
        bool threw = false;
        try {
            catalog.loadFolderStreaming(dir.path(), false, true, true, false, [] { return false; }, {});
        } catch (const std::exception &) {
            threw = true;
        }
        QVERIFY(threw);
#else
        QSKIP("práva složky se na Windows takto netestují");
#endif
    }

    // ── Metadata: rozměry fotky na výšku (EXIF orientace 6) ─────────────────
    void metadataReader_respectsExifOrientation()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("portrait.jpg");
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(exiftest::jpegWithExifThumb(exiftest::quadrantImage(640, 480),
                                            exiftest::quadrantImage(200, 150), 6));
        f.close();

        const ImageInfo info = ImageMetadataReader().read(path);
        QCOMPARE(info.width, 480);    // uložených 640×480 otočených o 90° = 480×640 na výšku
        QCOMPARE(info.height, 640);
    }

    void catalogStreaming_descendingReversesTheSortedResult()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        for (const char *name : {"a.jpg", "b.jpg", "c.jpg"}) {
            QVERIFY(writeFileOfSize(dir.filePath(QString::fromLatin1(name)), 1));
        }
        ImageCatalog catalog;
        const QStringList result = catalog.loadFolderStreaming(
            dir.path(), false, /*asc*/ false, true, false, [] { return false; }, {});
        QCOMPARE(QFileInfo(result.first()).fileName(), QStringLiteral("c.jpg"));
        QCOMPARE(QFileInfo(result.last()).fileName(), QStringLiteral("a.jpg"));
    }

    // Zrušení musí přerušit čtení hned, ne až po dočtení celé složky (na
    // pomalém úložišti to jsou minuty): po zrušení se nevydá už ani dávka.
    void catalogStreaming_cancelStopsReadingEarly()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        for (int i = 0; i < 60; ++i) {
            QVERIFY(writeFileOfSize(dir.filePath(QStringLiteral("f%1.jpg").arg(i, 3, 10, QLatin1Char('0'))), 1));
        }
        ImageCatalog catalog;
        int delivered = 0;
        bool cancelled = false;
        const QStringList result = catalog.loadFolderStreaming(
            dir.path(), false, true, true, false,
            [&] { return cancelled; },
            [&](const QStringList &batch) {
                delivered += batch.size();
                cancelled = true;   // uživatel zrušil po první dávce
            },
            /*maxBatch*/ 5, /*flushMs*/ 1000000);

        QVERIFY(result.isEmpty());
        QCOMPARE(delivered, 5);   // jen ta první, nic dalšího
    }

    void catalogStreaming_missingFolderThrows()
    {
        ImageCatalog catalog;
        bool threw = false;
        try {
            catalog.loadFolderStreaming(QStringLiteral("/tato/cesta/neexistuje"), false, true, true, false,
                                        [] { return false; }, {});
        } catch (const std::exception &) {
            threw = true;
        }
        QVERIFY(threw);
    }
    // ── CompanionIndex: párování z paměti ────────────────────────────────────
    // Musí dávat přesně to, co findCompanions() nad diskem — jen bez dotazů na úložiště.

    static QStringList listAllFiles(const QString &dir)
    {
        QStringList out;
        const QFileInfoList entries = QDir(dir).entryInfoList(QDir::Files);
        for (const QFileInfo &e : entries) {
            out.append(e.absoluteFilePath());
        }
        return out;
    }

    void companionIndex_matchesDiskLookup()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        for (const char *name : {"123.jpg", "123.mp4", "123.png", "999.jpg", "abc.mkv", "abc.jpg",
                                 "solo.jpg", "doc.jpg", "doc.pdf", "Photo.jpg", "photo.mp4", "note.txt"}) {
            QVERIFY(writeFileOfSize(dir.filePath(QString::fromLatin1(name)), 1));
        }
        const QStringList all = listAllFiles(dir.path());
        const CompanionIndex index = CompanionIndex::build(all);

        for (const QString &file : all) {
            QCOMPARE(index.companionsOf(file), CompanionFinder::findCompanions(file));
        }
        // a pár konkrétních, ať test nestojí jen na shodě dvou prázdných výsledků
        QCOMPARE(companionNames(index.companionsOf(dir.filePath("123.jpg"))),
                 (QStringList{QStringLiteral("123.mp4")}));
        QVERIFY(index.companionsOf(dir.filePath("doc.jpg")).isEmpty());   // PDF se nepáruje
        QVERIFY(index.companionsOf(dir.filePath("doc.pdf")).isEmpty());
        QVERIFY(index.companionsOf(dir.filePath("solo.jpg")).isEmpty());
    }

    void companionIndex_doesOnlyKnowWhatItWasGiven()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(writeFileOfSize(dir.filePath("x.jpg"), 1));
        QVERIFY(writeFileOfSize(dir.filePath("x.mp4"), 1));
        // Index sestavený BEZ x.mp4: nesáhne na disk, takže pár nenajde —
        // právě proto se používá jen nad kompletním seznamem.
        const CompanionIndex index = CompanionIndex::build({dir.filePath("x.jpg")});
        QVERIFY(index.companionsOf(dir.filePath("x.jpg")).isEmpty());
        QCOMPARE(CompanionFinder::findCompanions(dir.filePath("x.jpg")).size(), 1);
    }

    void companionIndex_neverPairsAcrossFolders()
    {
        QTemporaryDir a, b;
        QVERIFY(a.isValid() && b.isValid());
        const QString one = a.filePath("same.jpg");
        const QString other = b.filePath("same.mp4");
        const CompanionIndex index = CompanionIndex::build({one, other});
        QVERIFY(index.companionsOf(one).isEmpty());
    }
};

QTEST_GUILESS_MAIN(TestCore)
#include "test_core.moc"
