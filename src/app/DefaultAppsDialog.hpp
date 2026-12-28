#pragma once

#include <QDialog>
#include <QList>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>

class QCheckBox;
class QDialogButtonBox;

namespace pictureviewer {

// Výchozí programy systému pro přípony souborů (bez tečky).
class DefaultApps
{
public:
    struct Current {
        QString name;          // program, který soubor otevírá teď; prázdné = žádný
        bool isThisApp = false;
    };

    virtual ~DefaultApps() = default;
    virtual Current current(const QString &extension) const = 0;
    // thisApp = false vrátí program, který typ otevíral předtím. Systém se může
    // zeptat uživatele, proto výsledek přijde později (ve vlákně okna).
    virtual void change(const QString &extension, bool thisApp,
                        std::function<void(bool ok)> done) = 0;
};

#ifdef Q_OS_MACOS
std::unique_ptr<DefaultApps> systemDefaultApps();
#endif

// Výběr typů souborů, které se mají poklepáním otevírat v této aplikaci.
class DefaultAppsDialog : public QDialog
{
    Q_OBJECT

public:
    struct FileType {
        QString label;
        QStringList extensions;
    };
    struct Group {
        QString title;
        QList<FileType> types;
    };

    DefaultAppsDialog(std::shared_ptr<DefaultApps> apps, const QList<Group> &groups,
                      const QString &note, QWidget *parent = nullptr);

    void accept() override;

private:
    struct Row {
        QCheckBox *box;
        FileType type;
        bool initial;
    };
    struct Change {
        QString extension;
        bool thisApp;
    };

    void applyNext();

    std::shared_ptr<DefaultApps> m_apps;
    QList<Row> m_rows;
    QList<Change> m_changes;
    QStringList m_failed;
    QDialogButtonBox *m_buttons;
};

} // namespace pictureviewer
