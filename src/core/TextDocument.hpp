#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

namespace pictureviewer::textdoc {

// Dekóduje obsah textového souboru: BOM (UTF-8/16/32), jinak platné UTF-8,
// jinak Windows-1250 (starší české soubory).
QString decodeText(const QByteArray &data);

// Dekóduje text v uvedené znakové sadě (název jako v e-mailu, malými písmeny);
// neznámá nebo prázdná sada → stejná detekce jako decodeText().
QString decodeCharset(const QByteArray &data, const QByteArray &charset);

// Dekóduje HTML: BOM, platné UTF-8, jinak sada, kterou stránka sama uvádí.
QString decodeHtml(const QByteArray &html);

// HTML samo říká, v jakém je kódování (BOM, <meta charset> nebo XML hlavička).
bool declaresCharset(const QByteArray &html);

// Oddělovač CSV podle prvního řádku, který nějaký obsahuje (nad tabulkou bývá nadpis): ';', ',' nebo tabulátor.
QChar detectCsvDelimiter(const QString &text);

// Rozdělí CSV na řádky a buňky (uvozovky, zdvojené uvozovky, zalomení uvnitř
// buňky). Vrátí nejvýše maxRows řádků.
QList<QStringList> parseCsv(const QString &text, QChar delimiter, int maxRows);

// Odsadí JSON pro čtení. Mění jen bílé znaky mimo řetězce, takže pořadí klíčů
// i zápis čísel zůstávají jako v souboru (a funguje i na ořezaný soubor).
QString indentJson(const QString &json, qsizetype maxLength);

// Vyhodí <script> a <style>: skripty se nespouští a z CSS Qt umí zlomek, ale
// jejich zpracování umí trvat sekundy (a v miniatuře zaberou celý začátek).
QString stripScriptsAndStyles(const QString &html);

// Tabulky vnořené hlouběji než maxDepth rozloží na prostý obsah: sazba v Qt
// s každou úrovní zdražuje násobně a pár set bajtů by zamrazilo aplikaci.
// Omezí i hloubku ostatních vnořených prvků a šířku buněk (colspan/rowspan).
QString limitTableNesting(const QString &html, int maxDepth);

// Totéž pro HTML uvnitř Markdownu; ukázky kódu a adresy v <> zůstanou celé.
QString limitMarkdownHtml(const QString &markdown, int maxDepth);

// Markdown tabulka tak velká, že by její sazba zamrazila okno.
bool hasHugeMarkdownTable(const QString &markdown);

// Rozdělí řádky delší než maxLength: sazba v Qt roste s délkou řádku
// kvadraticky (1 MB bez konce řádku = desítky sekund).
QString wrapLongLines(const QString &text, qsizetype maxLength = 2000);

} // namespace pictureviewer::textdoc
