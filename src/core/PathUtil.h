#pragma once
// Conversions UTF-8 <-> UTF-16 pour les chemins de fichiers (API Windows en « W », _wfopen...).
// Les chaînes du projet sont en UTF-8 (REAPER, ImGui) ; Windows attend de l'UTF-16.

#include <string>

namespace rvf::path {

std::wstring Wide(const std::string& utf8);   // "" -> L""
std::string  Narrow(const wchar_t* w);        // nullptr ou L"" -> ""
std::string  Narrow(const std::wstring& w);
std::string  Native(std::string p);           // macOS : « \ » -> « / » (chemins donnés à REAPER ou à std::filesystem)

} // namespace rvf::path
