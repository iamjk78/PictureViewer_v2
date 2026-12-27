#pragma once

#include <QAbstractButton>
#include <QAction>
#include <QLayout>
#include <QToolBar>
#include <QToolButton>
#include <QWidget>

#include <algorithm>

namespace pictureviewer {

// Odebere z toolbaru kontejner vložený přes addWidget/insertWidget a uvolní ho.
// QToolBar::removeAction() akci ani její widget nemaže, takže při každém
// přestavění tlačítek (štítky, oblíbené, přesun) zůstával v paměti starý
// kontejner i akce.
inline void removeToolbarContainer(QToolBar *toolbar, QAction *action)
{
    QWidget *widget = toolbar->widgetForAction(action);
    toolbar->removeAction(action);
    if (widget != nullptr) {
        widget->deleteLater();
    }
    action->deleteLater();
}

// Klik myší nesmí tlačítku dát fokus: mezerník (slideshow, další obrázek) by ho
// pak stiskl znovu a třeba přesunul další soubor. Tlačítka, která fokus nemají
// vůbec (ikony toolbaru), ho nedostanou — po skrytí prvku s fokusem by na ně
// mohl přeskočit.
inline void dropClickFocus(QWidget *root)
{
    for (QAbstractButton *button : root->findChildren<QAbstractButton *>()) {
        if (button->focusPolicy() & Qt::ClickFocus) {
            button->setFocusPolicy(Qt::TabFocus);
        }
    }
}

// Tlačítka s glyfem místo textu (➕ ❌ ◀ …) čtečka obrazovky pojmenuje podle tooltipu.
// Jen QToolButton: tlačítkům navigace složek se text i tooltip mění za běhu.
inline void nameGlyphButtons(QWidget *root)
{
    for (QToolButton *button : root->findChildren<QToolButton *>()) {
        const QString text = button->text();
        if (button->accessibleName().isEmpty()
            && std::none_of(text.begin(), text.end(), [](QChar c) { return c.isLetter(); })) {
            button->setAccessibleName(button->toolTip());
        }
    }
}

inline QAction *firstSeparator(const QToolBar *toolbar)
{
    for (QAction *action : toolbar->actions()) {
        if (action->isSeparator()) {
            return action;
        }
    }
    return nullptr;
}

// Nahradí skupinu tlačítek v toolbaru. Každé je samostatná položka: co se
// nevejde do okna, zůstane dostupné pod » po jednom (společný kontejner by tam
// zmizel celý). before == nullptr přidá na konec.
template <typename Buttons>
void replaceToolbarButtons(QToolBar *toolbar, const QString &group, const Buttons &buttons,
                           QAction *before)
{
    for (QAction *action : toolbar->actions()) {
        if (action->property("buttonGroup").toString() == group) {
            removeToolbarContainer(toolbar, action);
        }
    }
    toolbar->layout()->setSpacing(4);
    for (auto *button : buttons) {
        button->setFocusPolicy(Qt::TabFocus);
        toolbar->insertWidget(before, button)->setProperty("buttonGroup", group);
    }
}

} // namespace pictureviewer
