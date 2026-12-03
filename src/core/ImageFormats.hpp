#pragma once

#include <QImageReader>
#include <QString>
#include <QStringList>

namespace pictureviewer {

inline QStringList supportedDocumentExtensions()
{
    return {
        ".pdf",
    };
}

// Textové dokumenty a e-maily — zobrazuje je přímo aplikace (DocumentView).
inline const QStringList &supportedTextExtensions()
{
    static const QStringList extensions = {
        ".txt", ".md", ".csv", ".htm", ".html", ".eml", ".msg", ".json",
    };
    return extensions;
}

// Kancelářské dokumenty — pro zobrazení se převádějí do PDF přes Microsoft Office.
inline const QStringList &supportedOfficeExtensions()
{
    static const QStringList extensions = {
        ".doc", ".docx", ".xls", ".xlsx", ".ppt", ".pptx",
    };
    return extensions;
}

inline bool isTextDocumentFile(const QString &suffix)
{
    return supportedTextExtensions().contains(suffix.toLower());
}

inline bool isMailFile(const QString &suffix)
{
    return suffix.compare(QLatin1String(".eml"), Qt::CaseInsensitive) == 0
           || suffix.compare(QLatin1String(".msg"), Qt::CaseInsensitive) == 0;
}

inline bool isOfficeFile(const QString &suffix)
{
    return supportedOfficeExtensions().contains(suffix.toLower());
}

// Textový nebo kancelářský dokument (PDF sem nepatří — má vlastní cestu).
inline bool isViewableDocument(const QString &suffix)
{
    return isTextDocumentFile(suffix) || isOfficeFile(suffix);
}

// Typy dokumentů, které si uživatel zapíná a vypíná v Nastavení.
struct DocumentType {
    const char *id;       // klíč v nastavení
    const char *label;    // text v menu
    QStringList extensions;
};

inline const QList<DocumentType> &documentTypes()
{
    static const QList<DocumentType> types = {
        {"word",       "Word (.doc, .docx)",       {".doc", ".docx"}},
        {"excel",      "Excel (.xls, .xlsx)",      {".xls", ".xlsx"}},
        {"powerpoint", "PowerPoint (.ppt, .pptx)", {".ppt", ".pptx"}},
        {"email",      "E-maily (.eml, .msg)",     {".eml", ".msg"}},
        {"html",       "Webové stránky (.htm, .html)", {".htm", ".html"}},
        {"text",       "Text (.txt)",              {".txt"}},
        {"csv",        "Tabulky CSV (.csv)",       {".csv"}},
        {"json",       "JSON (.json)",             {".json"}},
        {"markdown",   "Markdown (.md)",           {".md"}},
    };
    return types;
}

// Přípony obrázků odvozené z Qt image pluginů nainstalovaných v systému
// (JPEG, PNG, GIF, BMP, WEBP, TIFF a podle build/pluginů i HEIC, AVIF, SVG…).
// Počítá se jednou (function-local static) — QImageReader vrací názvy formátů
// bez tečky a malými písmeny, doplníme úvodní tečku.
//
// POZOR: Qt může mezi "image" formáty hlásit i 'pdf' (přes nainstalovaný
// plugin). PDF ale musí jít přes PDF render, ne přes obrázkový dekodér, a řídí
// se přepínačem zpracování PDF — proto dokumentové přípony z tohoto seznamu
// explicitně vyřazujeme.
inline const QStringList &supportedImageExtensions()
{
    static const QStringList extensions = [] {
        const QStringList documents = supportedDocumentExtensions()
                                      + supportedTextExtensions() + supportedOfficeExtensions();
        QStringList result;
        QList<QByteArray> formats = QImageReader::supportedImageFormats();
        formats.removeAll("svgz");   // komprimované SVG nejde bezpečně očistit
        result.reserve(formats.size());
        for (const QByteArray &format : formats) {
            const QString ext = QStringLiteral(".") + QString::fromLatin1(format).toLower();
            if (!documents.contains(ext)) {
                result.append(ext);
            }
        }
        return result;
    }();
    return extensions;
}

inline bool isSupportedImageExtension(const QString &suffix)
{
    return supportedImageExtensions().contains(suffix.toLower());
}

inline bool isSupportedDocumentExtension(const QString &suffix)
{
    return supportedDocumentExtensions().contains(suffix.toLower());
}

inline bool isSupportedFileExtension(const QString &suffix)
{
    return isSupportedImageExtension(suffix) || isSupportedDocumentExtension(suffix)
           || isViewableDocument(suffix);
}

inline bool isPdfFile(const QString &suffix)
{
    return isSupportedDocumentExtension(suffix);
}

// Video formáty kompatibilní s Qt Multimedia
inline const QStringList &supportedVideoExtensions()
{
    static const QStringList extensions = {
        ".mp4", ".mkv", ".avi", ".mov", ".ts", ".mpg", ".mpeg",
        ".webm", ".wmv", ".m4v", ".flv", ".f4v", ".m2ts", ".mts",
        ".3gp", ".3g2", ".divx", ".asf",
    };
    return extensions;
}

inline bool isVideoFile(const QString &suffix)
{
    return supportedVideoExtensions().contains(suffix.toLower());
}

} // namespace pictureviewer
