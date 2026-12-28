#include "app/DefaultAppsDialog.hpp"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QVBoxLayout>

namespace pictureviewer {

DefaultAppsDialog::DefaultAppsDialog(std::shared_ptr<DefaultApps> apps, const QList<Group> &groups,
                                     const QString &note, QWidget *parent)
    : QDialog(parent)
    , m_apps(std::move(apps))
    , m_buttons(new QDialogButtonBox(this))
{
    setWindowTitle(tr("Výchozí aplikace pro soubory"));

    auto *layout = new QVBoxLayout(this);
    auto *intro = new QLabel(tr("Zaškrtnuté typy souborů se poklepáním otevřou v PictureVieweru. "
                                "Zrušením zaškrtnutí se vrátí původní aplikace."), this);
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto *columns = new QHBoxLayout;
    for (const Group &group : groups) {
        auto *box = new QGroupBox(group.title, this);
        auto *grid = new QGridLayout(box);
        for (const FileType &type : group.types) {
            bool all = true;
            QStringList others;
            for (const QString &extension : type.extensions) {
                const DefaultApps::Current current = m_apps->current(extension);
                all = all && current.isThisApp;
                if (!current.isThisApp && !current.name.isEmpty() && !others.contains(current.name)) {
                    others.append(current.name);
                }
            }
            auto *check = new QCheckBox(type.label, box);
            check->setChecked(all);
            check->setToolTip(QStringLiteral(".") + type.extensions.join(QStringLiteral(", .")));
            auto *app = new QLabel(all ? tr("PictureViewer") : others.join(QStringLiteral(", ")), box);
            app->setEnabled(false);   // jen informace, ztlumeně
            const int row = grid->rowCount();
            grid->addWidget(check, row, 0);
            grid->addWidget(app, row, 1);
            m_rows.append({check, type, all});
        }
        grid->setColumnStretch(1, 1);
        grid->setRowStretch(grid->rowCount(), 1);
        columns->addWidget(box);
    }
    layout->addLayout(columns);

    if (!note.isEmpty()) {
        auto *noteLabel = new QLabel(note, this);
        noteLabel->setWordWrap(true);
        layout->addWidget(noteLabel);
    }

    m_buttons->addButton(tr("Použít"), QDialogButtonBox::AcceptRole);
    m_buttons->addButton(tr("Zrušit"), QDialogButtonBox::RejectRole);
    connect(m_buttons, &QDialogButtonBox::accepted, this, &DefaultAppsDialog::accept);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &DefaultAppsDialog::reject);
    layout->addWidget(m_buttons);
}

void DefaultAppsDialog::accept()
{
    if (!m_changes.isEmpty()) {
        return;   // už se mění
    }
    m_failed.clear();
    for (const Row &row : std::as_const(m_rows)) {
        const bool wanted = row.box->isChecked();
        if (wanted == row.initial) {
            continue;
        }
        for (const QString &extension : row.type.extensions) {
            m_changes.append({extension, wanted});
        }
    }
    setEnabled(m_changes.isEmpty());
    applyNext();
}

// Po jednom: na některé typy se systém ptá a dotazy by se překryly.
void DefaultAppsDialog::applyNext()
{
    // Přípony téhož typu (jpg a jpeg) změnil už první krok.
    while (!m_changes.isEmpty()
           && m_apps->current(m_changes.first().extension).isThisApp == m_changes.first().thisApp) {
        m_changes.removeFirst();
    }
    if (m_changes.isEmpty()) {
        setEnabled(true);
        if (!m_failed.isEmpty()) {
            QMessageBox::warning(this, tr("Výchozí aplikace pro soubory"),
                tr("Výchozí aplikaci se nepodařilo změnit pro: %1.\n\nZměnit ji můžete i ve "
                   "Finderu: pravým tlačítkem na soubor → Informace → Otevřít v aplikaci → "
                   "Změnit vše…").arg(m_failed.join(QStringLiteral(", "))));
        }
        QDialog::accept();
        return;
    }
    const Change change = m_changes.first();
    m_apps->change(change.extension, change.thisApp,
                   [dialog = QPointer<DefaultAppsDialog>(this), change](bool ok) {
        if (!dialog) {
            return;
        }
        dialog->m_changes.removeFirst();
        if (!ok) {
            dialog->m_failed.append(QStringLiteral(".") + change.extension);
        }
        dialog->applyNext();
    });
}

} // namespace pictureviewer
