#pragma once
// Projet REAPER (texte RPP) à partir d'une session mise en forme. Seul fichier du cœur qui connaît
// REAPER, et seulement son format de fichier.
#include "ptx/Arrange.h"

namespace ptx {

std::vector<std::string> WriteRpp(const Arrangement& a, const Session& s);

} // namespace ptx
