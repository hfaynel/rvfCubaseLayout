#pragma once
#include "imgui.h"
#include <string>
#include <vector>

// Thème rvfCubaseLayout : couleurs, polices, métriques — inspiré de la charte sombre de Cubase.
// Toutes les couleurs passent par ici pour pouvoir brancher plus tard ta palette
// rvf (rvf_ColorPalette / rvf_UIStudio) sans toucher aux vues.
namespace rvf::theme {

namespace col {
constexpr ImU32 rgb(unsigned r, unsigned g, unsigned b, unsigned a = 255)
{ return (a << 24) | (b << 16) | (g << 8) | r; }   // format ImU32 (ABGR)

// Fonds
// Palette « Cubase Hub » (couleurs mesurées sur une capture de Cubase 15) :
// gris neutres sans teinte bleue, sélection en gris clair avec texte noir.
inline ImU32 WindowBg      = rgb(0x27, 0x28, 0x2A);  // fond général
inline ImU32 PanelBg       = rgb(0x31, 0x32, 0x34);  // panneaux
inline ImU32 SectionBg     = rgb(0x67, 0x68, 0x69);  // en-têtes de section (Inspector de Cubase)
inline ImU32 SectionHover  = rgb(0x72, 0x73, 0x74);
inline ImU32 SectionBevel  = rgb(0x7D, 0x7E, 0x7F);  // liseré clair en haut des en-têtes
inline ImU32 SectionOpen   = rgb(0x26, 0x28, 0x29);  // corps de section (Inspector de Cubase)
// Champs de l'Inspector (mesurés sur Cubase 15) : cadre sombre bordé de gris
inline ImU32 FieldBg       = rgb(0x1D, 0x1E, 0x1F);
inline ImU32 FieldHover    = rgb(0x26, 0x27, 0x28);
inline ImU32 FieldBorder   = rgb(0x5C, 0x5D, 0x5E);
inline ImU32 OutputMaster  = rgb(0x9C, 0xCF, 0x9E);  // sortie vers le master (MixConsole, Inspector) : vert pâle
inline ImU32 ShapeAccent   = rgb(0xA6, 0xE2, 0x9A);  // fenêtre Automation Shapes : sélection, pastilles (vert pâle)
inline ImU32 SliderTrack   = rgb(0x3F, 0x40, 0x40);  // rail fin des sliders
inline ImU32 VolumeBlue    = rgb(0x59, 0xB9, 0xFF);  // partie remplie du volume
inline ImU32 Bevel         = rgb(0x57, 0x59, 0x5A);  // liseré clair en haut des boutons
inline ImU32 SlotBg        = rgb(0x3B, 0x3C, 0x3E);
inline ImU32 SlotHover     = rgb(0x47, 0x48, 0x4A);
inline ImU32 Border        = rgb(0x25, 0x27, 0x29);  // séparations
inline ImU32 Groove        = rgb(0x1E, 0x1F, 0x21);  // rainures (fader, vu-mètre)
// Texte
inline ImU32 Text          = rgb(0xF3, 0xF3, 0xF5);
inline ImU32 TextDim       = rgb(0xAF, 0xB1, 0xB0);
inline ImU32 TextDark      = rgb(0x0A, 0x0A, 0x0A);
// Sélection / actif : gris clair du Hub (le texte posé dessus passe en noir)
inline ImU32 Accent        = rgb(0xD4, 0xD4, 0xD4);
// Boutons d'état (couleurs fonctionnelles de Cubase, inchangées)
inline ImU32 Mute          = rgb(0xC2, 0xB4, 0x38);  // jaune Cubase
inline ImU32 MuteDefeat    = rgb(0xF0, 0x96, 0x3C);  // Solo defeat (Alt+clic sur S), orange Cubase
inline ImU32 Monitor       = rgb(0xE9, 0xA8, 0x2B);  // monitoring d'entrée
inline ImU32 Solo          = rgb(0xD9, 0x4E, 0x36);  // rouge Cubase
inline ImU32 Arm           = rgb(0xE0, 0x46, 0x46);
inline ImU32 Read          = rgb(0x3D, 0xC2, 0x4C);
inline ImU32 Write         = rgb(0xE0, 0x46, 0x46);
inline ImU32 PowerOn       = rgb(0x3D, 0xC2, 0x4C);
inline ImU32 ButtonOff     = rgb(0x47, 0x48, 0x4A);
inline ImU32 ButtonOffHover= rgb(0x52, 0x53, 0x55);
inline ImU32 FaderCap      = rgb(0xD4, 0xD4, 0xD4);
inline ImU32 MasterFaderCap= rgb(0xDF, 0x43, 0x28);  // fader du master dans la MixConsole (rouge Cubase)
inline ImU32 FaderFill     = rgb(0x8C, 0x8D, 0x8F);  // partie remplie du fader horizontal
// Fader vertical et vu-mètre du Channel (mesurés sur une capture de Cubase 15)
inline ImU32 FaderZone     = rgb(0x1D, 0x1E, 0x1E);  // fond de la course
inline ImU32 FaderRail     = rgb(0x0D, 0x0D, 0x0D);  // rainure
inline ImU32 FaderTick     = rgb(0x74, 0x78, 0x7C);  // graduations dans la course (traits gris clair, comme Cubase)
inline ImU32 CapTop        = rgb(0xBF, 0xBD, 0x89);  // curseur ivoire : liseré haut
inline ImU32 CapUpper      = rgb(0xD5, 0xD4, 0xB3);
inline ImU32 CapUpper2     = rgb(0xEB, 0xE9, 0xDA);
inline ImU32 CapLine       = rgb(0x54, 0x53, 0x50);  // ligne centrale
inline ImU32 CapLower      = rgb(0xF3, 0xF2, 0xE8);
inline ImU32 CapLower2     = rgb(0xF8, 0xF8, 0xF4);
inline ImU32 CapBottom     = rgb(0xAF, 0xAC, 0x6C);  // liseré bas
inline ImU32 CapShadow     = rgb(0x58, 0x57, 0x39);
inline ImU32 MeterBg       = rgb(0x1D, 0x1E, 0x1E);
inline ImU32 MeterCyanLow  = rgb(0x1B, 0xDC, 0xF3);  // bas du vu-mètre
inline ImU32 MeterCyanHigh = rgb(0x2A, 0xFF, 0xD2);  // vers 0 dB
inline ImU32 MeterClip     = rgb(0xE0, 0x46, 0x46);  // au-dessus de 0 dB
// Fenêtre de projet (mesurés sur une capture de Cubase 15)
inline ImU32 RulerBg       = rgb(0x1F, 0x20, 0x22);
inline ImU32 RulerCycle    = rgb(0x58, 0x5C, 0x5D);  // bande du cycle dans la règle
inline ImU32 RulerText     = rgb(0xC8, 0xCA, 0xCC);
inline ImU32 LaneBg        = rgb(0x27, 0x28, 0x2A);  // fond de la timeline (= fond général, comme l'Inspector)
inline ImU32 LaneCycle     = rgb(0x38, 0x39, 0x3B);  // fond dans la zone de cycle
inline ImU32 LaneSelected  = rgb(0x1C, 0x1D, 0x20);  // piste sélectionnée
inline ImU32 LaneSeparator = rgb(0x1A, 0x1B, 0x1C);
inline ImU32 GridBar       = rgb(0x3A, 0x3B, 0x3D);  // lignes de mesure
inline ImU32 GridBeat      = rgb(0x30, 0x31, 0x33);  // lignes de temps
inline ImU32 EnvLaneBg     = rgb(0x1A, 0x1B, 0x1D);
inline ImU32 PlayCursor    = rgb(0xF0, 0xF0, 0xF0);
inline ImU32 EditCursor    = rgb(0x5E, 0xB5, 0xE8);
inline ImU32 Hitpoint      = rgb(0x9C, 0xD4, 0xF0);  // hitpoint détecté (rvf Editor, vue projet)
inline ImU32 HitpointManual= rgb(0xFF, 0xC8, 0x5A);  // hitpoint ajouté / déplacé à la main
inline ImU32 HitThreshold  = rgb(0xFF, 0x9F, 0x1C);  // lignes de threshold des hitpoints
inline ImU32 TimeSelection = rgb(0x5E, 0xB5, 0xE8, 46);
inline ImU32 ScrollTrack   = rgb(0x27, 0x28, 0x2A);
inline ImU32 ScrollThumb   = rgb(0x6A, 0x6B, 0x6D);
inline ImU32 MeterHigh     = rgb(0xE0, 0x46, 0x46);
inline ImU32 NoTrackColor  = rgb(0x6E, 0x6F, 0x71);
inline ImU32 MidiTrackColor= rgb(0xFF, 0xFF, 0xFF);  // piste MIDI sans couleur perso
// Slots d'inserts / sends (mesurés sur une capture de Cubase 15)
inline ImU32 SlotOn        = rgb(0x2B, 0x6E, 0x82);  // plugin / send actif
inline ImU32 SlotRack      = rgb(0x2E, 0x78, 0x66);  // M/S Inserts et plugins de ses voies (vert d'eau)
inline ImU32 ExportButton  = rgb(0x33, 0x4A, 0x5E);  // fond du bouton Export de la Toolbar (bleu ardoise discret)
inline ImU32 SlotOff       = rgb(0x3B, 0x3C, 0x3E);  // bypassé
inline ImU32 SlotEmpty     = rgb(0x20, 0x22, 0x24);  // emplacement libre
inline ImU32 SendPost      = rgb(0x7C, 0x50, 0x3E);  // boîte de send post-fader (mesurée sur Cubase 15)
inline ImU32 SendPostBar   = rgb(0xD4, 0x6E, 0x38);  // sa barre de niveau
inline ImU32 SendPre       = rgb(0x35, 0x55, 0x75);  // boîte de send pré-fader
inline ImU32 SendPreBar    = rgb(0x3F, 0x8F, 0xD8);  // sa barre de niveau
inline ImU32 SlotLine      = rgb(0x1B, 0x1D, 0x1F);  // filet entre emplacements libres
inline ImU32 GlobalOn      = rgb(0x58, 0x92, 0xB4);  // bouton « tout activer » allumé
inline ImU32 Freeze        = rgb(0xF0, 0x96, 0x3C);  // bouton Freeze allumé (orange Cubase)
inline ImU32 DisabledVeil  = rgb(0x2A, 0x2B, 0x2D);  // voile d'une piste désactivée (Disable Track)
inline ImU32 FrozenTint    = rgb(0x7C, 0xC4, 0xF2);  // piste gelée : teinte « glace » de la lane, de l'en-tête et des items
// Liste de pistes (mesurés sur Cubase 15)
inline ImU32 TrackBody     = rgb(0x26, 0x28, 0x29);  // zone d'infos d'une piste
inline ImU32 TrackSelected = rgb(0xBB, 0xBC, 0xBC);  // piste sélectionnée (texte noir)
inline ImU32 TrackSeparator= rgb(0x10, 0x11, 0x12);  // trait entre deux pistes
inline ImU32 GlobalBlock   = rgb(0x9C, 0xA9, 0xB5);
inline ImU32 ItemMuted     = rgb(0xFF, 0xFF, 0xFF, 0xB4);  // item muet : blanc translucide (couleur de piste ignorée)  // bloc des pistes globales (signature / tempo)
} // namespace col

// Métriques de base (en pixels à 100 %, multipliées par l'échelle DPI).
// Couleurs et métriques sont des variables : la fenêtre Settings les modifie (et les mémorise).
namespace metric {
inline float RowHeight     = 22.f;   // champs, slots
inline float SectionHeight = 15.f;   // en-têtes de section (Inserts, Routing...)
inline float TitleHeight   = 22.f;   // titre de piste du Channel / de l'Inspector
inline constexpr float SmallButton   = 18.f;
inline constexpr float Rounding      = 3.f;
inline constexpr float Gap           = 3.f;
}

// Réglages modifiables (fenêtre Settings) : liste, chargement / sauvegarde (ExtState), version
struct ColorSetting  { const char* key; const char* label; const char* group; ImU32* value; ImU32 def; };
struct MetricSetting { const char* key; const char* label; float* value; float def, min, max; };
std::vector<ColorSetting>&  ColorSettings();
std::vector<MetricSetting>& MetricSettings();
// Couleurs des vu-mètres (comme « Metering - Appearance » de Cubase) : des repères en dB, chacun
// avec une couleur au-dessus et une couleur en dessous ; entre deux repères, dégradé.
struct MeterStop { float db; ImU32 below, above; };
std::vector<MeterStop>& MeterStops();          // triés par dB croissant
std::vector<MeterStop>  DefaultMeterStops();
ImU32 MeterColorAt(float db);

void     LoadSettings();     // au démarrage (mémorise d'abord les valeurs par défaut)
void     SaveSettings();     // seulement ce qui diffère des valeurs par défaut
unsigned Generation();       // change à chaque modification : les fenêtres réappliquent le style
void     Touch();            // signale une modification (puis SaveSettings)

void LoadFonts(ImGuiIO& io, float scale);
// Une autre police que Segoe UI (chemin vide). Grasse vide : la normale. Les fenêtres rechargent
// quand FontGeneration() change ; une police illisible est abandonnée au chargement.
struct FontFile { std::string path; int index = 0; };
bool     FontUsable(const FontFile& file);   // lisible, avec des lettres
void     SetFonts(const FontFile& regular, const FontFile& bold);
unsigned FontGeneration();
void ApplyStyle(ImGuiStyle& style, float scale);

ImFont* Regular();
ImFont* Bold();
ImFont* TitleFont();                              // grasse à kTitleScale x la taille normale : lettres de « REAPER » seulement (Hub)
inline constexpr float kTitleScale = 3.4f;

// --- Police d'icônes rvf (intégrée à la DLL, seul jeu d'icônes) -------------------------------------
// Nos icônes et nos boutons M/S/R/W... prennent ses glyphes, par ExternalIcons() / ExternalGlyph()
// (mêmes codes que la police Cubase, plus les codes propres à rvf en U+EF00...).
// Tailles réglables (Settings > Icons) : toutes les
// icônes (1 = taille dessinée), et les lettres des boutons M, S, R, W, e (0,78 = un peu plus petites)
float       IconScale();
void        SetIconScale(float k);
float       LetterScale();
void        SetLetterScale(float k);
constexpr float kDefaultLetterScale = 0.78f;
ImFont*     ExternalIcons();                // police rvf chargée dans le contexte courant, ou nullptr
// Glyphe de la police rvf pour une icône Lucide (ICON_xxx), un libellé de bouton (« M », « S »,
// « R », « W », « » = armement) ou un nom spécial (« #play », « #stop »...). 0 = pas d'équivalent.
unsigned    ExternalGlyph(const char* iconOrLabel);
bool        IsRvfIconFont();                // police d'icônes chargée = police rvf (glyphe U+EF00)

// Texte lisible sur un fond de couleur donnée (noir ou blanc selon la luminance)
ImU32 ContrastText(ImU32 bg);
ImU32 Lighten(ImU32 c, float amount);   // amount -1..1
// Intérieur d'une forme d'onde sur un fond de cette couleur (mode contour, façon Cubase) : même teinte,
// plus vive et un peu plus foncée
ImU32 WaveFill(ImU32 body);

} // namespace rvf::theme
