// Testy dialogů: čitelnost nápovědy v obou paletách, výchozí tlačítka (Enter)
// a popisky ovládacích prvků bez viditelného textu.

#include "GuiTestSupport.hpp"

#include <algorithm>
#include <cmath>

#include "app/CategoryDialogs.hpp"
#include "app/FolderDeleteDialog.hpp"
#include "app/HelpDialog.hpp"
#include "app/MoveDialogs.hpp"

#include <QLineEdit>
#include <QPushButton>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextDocument>

namespace {

QPalette lightPalette()
{
    QPalette p;
    p.setColor(QPalette::Base, QColor("#ffffff"));
    p.setColor(QPalette::AlternateBase, QColor("#f2f2f2"));
    p.setColor(QPalette::Text, QColor("#1a1a1a"));
    p.setColor(QPalette::Link, QColor("#0a4fa0"));
    p.setColor(QPalette::Mid, QColor("#b4b4b4"));
    return p;
}

QPalette darkPalette()
{
    QPalette p;
    p.setColor(QPalette::Base, QColor("#1e1e1e"));
    p.setColor(QPalette::AlternateBase, QColor("#2b2b2b"));
    p.setColor(QPalette::Text, QColor("#e8e8e8"));
    p.setColor(QPalette::Link, QColor("#7fb8ff"));
    p.setColor(QPalette::Mid, QColor("#4a4a4a"));
    return p;
}

// WCAG poměr kontrastu mezi dvěma barvami (1 až 21).
double contrastRatio(const QColor &a, const QColor &b)
{
    auto luminance = [](const QColor &c) {
        auto channel = [](double v) {
            v /= 255.0;
            return v <= 0.03928 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * channel(c.red()) + 0.7152 * channel(c.green()) + 0.0722 * channel(c.blue());
    };
    const double la = luminance(a);
    const double lb = luminance(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

QPushButton *buttonWithText(QWidget *parent, const QString &text)
{
    for (QPushButton *btn : parent->findChildren<QPushButton *>()) {
        if (btn->text() == text) {
            return btn;
        }
    }
    return nullptr;
}

QPushButton *defaultButton(QWidget *parent)
{
    for (QPushButton *btn : parent->findChildren<QPushButton *>()) {
        if (btn->isDefault()) {
            return btn;
        }
    }
    return nullptr;
}

// Barevné vzorky mají popisek jen v accessibleName (bez něj by byly neviditelné pro čtečku).
QList<QPushButton *> swatchButtons(QWidget *parent)
{
    QList<QPushButton *> result;
    for (QPushButton *btn : parent->findChildren<QPushButton *>()) {
        if (btn->accessibleName().startsWith(QLatin1String("Barva "))) {
            result.append(btn);
        }
    }
    return result;
}

} // namespace

class TestGuiDialogs : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        setupTestConfig();
    }

    void init()
    {
        removeTestConfig();
    }

    void cleanupTestCase()
    {
        removeTestConfig();
    }

    // Každý textový fragment nápovědy musí mít kontrast ≥ 4,5 vůči pozadí, a to
    // v obou paletách. Pozadí bez explicitní barvy může být Base i AlternateBase
    // (buňky tabulky), proto se kontroluje vůči oběma.
    void helpTextContrastInLightAndDarkPalette_data()
    {
        QTest::addColumn<QPalette>("palette");
        QTest::newRow("light") << lightPalette();
        QTest::newRow("dark") << darkPalette();
    }

    void helpTextContrastInLightAndDarkPalette()
    {
        QFETCH(QPalette, palette);

        const QString html =
            "<h2>Nadpis</h2>"
            "<h3>Podnadpis</h3>"
            "<p>Odstavec <kbd>Ctrl</kbd> s textem.</p>"
            "<table><tr><th>Akce</th><th>Zkratka</th></tr>"
            "<tr><td>Otevřít</td><td><kbd>Ctrl+O</kbd></td></tr></table>"
            "<p class='note'>Poznámka pod čarou.</p>";
        HelpDialog dialog(QStringLiteral("Test"), html);
        dialog.setPalette(palette);

        auto *browser = dialog.findChild<QTextBrowser *>();
        QVERIFY(browser);
        const QColor base = palette.color(QPalette::Base);
        QCOMPARE(browser->palette().color(QPalette::Base), base);

        int checked = 0;
        const QTextDocument *doc = browser->document();
        for (QTextBlock block = doc->begin(); block.isValid(); block = block.next()) {
            for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
                const QTextFragment fragment = it.fragment();
                if (!fragment.isValid() || fragment.text().trimmed().isEmpty()) {
                    continue;
                }
                const QTextCharFormat format = fragment.charFormat();
                const QColor text = format.hasProperty(QTextFormat::ForegroundBrush)
                    ? format.foreground().color()
                    : palette.color(QPalette::Text);

                QList<QColor> backgrounds;
                if (format.hasProperty(QTextFormat::BackgroundBrush)) {
                    backgrounds.append(format.background().color());
                } else {
                    backgrounds = {base, palette.color(QPalette::AlternateBase)};
                }
                for (const QColor &bg : backgrounds) {
                    const double ratio = contrastRatio(text, bg);
                    QVERIFY2(ratio >= 4.5,
                             qPrintable(QStringLiteral("„%1“: %2 na %3 má kontrast %4")
                                            .arg(fragment.text(), text.name(), bg.name())
                                            .arg(ratio, 0, 'f', 2)));
                }
                ++checked;
            }
        }
        QVERIFY(checked >= 6);
    }

    // Stylesheet se má skutečně použít: nadpis dostane barvu z palety, ne výchozí.
    void helpHeadingUsesPaletteLink()
    {
        HelpDialog dialog(QStringLiteral("Test"), QStringLiteral("<h2>Nadpis</h2>"));
        dialog.setPalette(darkPalette());

        const QTextDocument *doc = dialog.findChild<QTextBrowser *>()->document();
        const QTextFragment heading = doc->begin().begin().fragment();
        QCOMPARE(heading.text(), QStringLiteral("Nadpis"));
        QCOMPARE(heading.charFormat().foreground().color(), darkPalette().color(QPalette::Link));
    }

    // Změna palety za běhu (přepnutí tmavého režimu) přepíše barvy otevřeného dialogu.
    void helpRecolorsWhenPaletteChanges()
    {
        HelpDialog dialog(QStringLiteral("Test"), QStringLiteral("<h2>Nadpis</h2>"));
        dialog.setPalette(lightPalette());
        dialog.setPalette(darkPalette());

        const QTextDocument *doc = dialog.findChild<QTextBrowser *>()->document();
        const QTextFragment heading = doc->begin().begin().fragment();
        QCOMPARE(heading.charFormat().foreground().color(), darkPalette().color(QPalette::Link));
    }

    // Enter v dialogu nového štítku musí potvrdit dialog, ne vybrat barvu.
    void enterConfirmsNewCategoryDialog()
    {
        NewCategoryDialog dialog;
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        dialog.findChild<QLineEdit *>()->setText(QStringLiteral("Dovolená"));

        QList<QPushButton *> swatches = swatchButtons(&dialog);
        QCOMPARE(swatches.size(), 20);
        QVERIFY(defaultButton(&dialog));
        QCOMPARE(defaultButton(&dialog)->text(), QStringLiteral("OK"));

        QTest::keyClick(swatches.first(), Qt::Key_Return);

        QCOMPARE(dialog.result(), static_cast<int>(QDialog::Accepted));
        QVERIFY(!dialog.selectedColor().isValid());
    }

    void swatchesDoNotAutoDefault()
    {
        NewCategoryDialog category;
        NewMoveButtonDialog move;
        for (QDialog *dialog : {static_cast<QDialog *>(&category), static_cast<QDialog *>(&move)}) {
            const QList<QPushButton *> swatches = swatchButtons(dialog);
            QCOMPARE(swatches.size(), 20);
            for (QPushButton *btn : swatches) {
                QVERIFY(!btn->autoDefault());
                QVERIFY(!btn->isDefault());
            }
            QCOMPARE(defaultButton(dialog)->text(), QStringLiteral("OK"));
        }
    }

    void newMoveButtonDialogDefaultIsOk()
    {
        NewMoveButtonDialog dialog;
        QCOMPARE(defaultButton(&dialog)->text(), QStringLiteral("OK"));
        QVERIFY(!buttonWithText(&dialog, QStringLiteral("Vybrat složku…"))->autoDefault());
    }

    // Destruktivní dialogy musí mít výchozí Zrušit, Enter nesmí nic smazat.
    void destructiveDialogsDefaultToCancel()
    {
        FolderDeleteConfirmDialog folder(QStringLiteral("/tmp/x"), {QStringLiteral("a.jpg")});
        QCOMPARE(defaultButton(&folder)->text(), QStringLiteral("Zrušit, nic nemazat"));

        CompanionActionDialog companions(QStringLiteral("a.jpg"), {QStringLiteral("a.mp4")},
                                         QStringLiteral("smazat"), true);
        QCOMPARE(defaultButton(&companions)->text(), QStringLiteral("Zrušit"));
    }

    // Vstupy bez viditelného popisku musí mít accessibleName.
    void controlsHaveAccessibleNames()
    {
        NewCategoryDialog category;
        QVERIFY(!category.findChild<QLineEdit *>()->accessibleName().isEmpty());
        for (QPushButton *btn : swatchButtons(&category)) {
            QVERIFY(!btn->accessibleName().isEmpty());
        }

        NewMoveButtonDialog move;
        QVERIFY(!move.findChild<QLineEdit *>()->accessibleName().isEmpty());
        for (QPushButton *btn : swatchButtons(&move)) {
            QVERIFY(!btn->accessibleName().isEmpty());
        }
    }
};

PV_GUI_TEST_MAIN(TestGuiDialogs)
#include "gui_dialogs.moc"
