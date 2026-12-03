#pragma once

#include <QString>

#include <functional>

namespace pictureviewer {

// true = obsah souboru není stažený (OneDrive, iCloud…): vypadá jako běžný
// soubor, ale každé čtení čeká na cloud, klidně desítky sekund. Takový soubor
// se nesmí otevírat při zobrazování ani pro miniaturu — QImageReader při tom
// drží globální zámek a zamrzne s ním i UI. Zjišťuje se jen z atributů.
bool isCloudOnly(const QString &path);

// Test: nahradí zjišťování atributů (prázdná funkce = zpět na skutečné).
void setCloudOnlyCheckForTesting(std::function<bool(const QString &)> check);

} // namespace pictureviewer
