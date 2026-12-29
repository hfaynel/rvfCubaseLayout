#pragma once
#include "imgui.h"
#include <string>

// Widgets dessinés à la main (ImDrawList) pour le rendu « Cubase ».
// Règle : chaque widget repose sur un InvisibleButton, donc les fonctions
// ImGui::IsItemHovered / IsItemActivated / IsItemDeactivatedAfterEdit marchent
// juste après l'appel (utile pour poser un point d'undo au relâchement).
namespace rvf::ui {

float S();   // échelle DPI courante (taille de police / 13.5)

// Glyphe de la police d'icônes externe (Steinberg Icons...) centré en c, s'il y en a un pour cette
// clé (icône Lucide, libellé « M »..., nom « #play »...). Renvoie false sinon (dessiner l'original).
bool ExternalIcon(ImDrawList* dl, ImVec2 c, ImU32 color, const char* key, float scale = 1.f);

// En-tête de section repliable pleine largeur (« Routing », « Inserts »...).
// `badge` : petit texte aligné à droite (nombre d'inserts, etc.), peut être nullptr.
// fill : en-tête entier de cette couleur, texte foncé (une section « en service »)
bool SectionHeader(const char* label, bool* open, const char* badge = nullptr, ImU32 accent = 0, ImU32 fill = 0);

// Corps de section (fond légèrement plus sombre, marges internes).
// À encadrer : if (SectionHeader(...)) { BeginSectionBody("id"); ... EndSectionBody(); }
// height (pixels, 0 = automatique) : si fourni, une poignée sous la section permet de la
// redimensionner ; EndSectionBody renvoie true quand l'utilisateur relâche (à sauvegarder).
void BeginSectionBody(const char* id, float* height = nullptr);
bool EndSectionBody(float* height = nullptr);

// Bandeau titre de la piste (fond = couleur de la piste). Double-clic -> renommer.
// Renvoie true si le nom a été modifié (newName rempli).
bool TrackTitle(const char* id, const char* name, ImU32 color, int trackNumber,
                char* newName, int newNameSize);

// Bouton carré façon Cubase (M, S, R, W). Libellé vide = pastille ronde (armement). Renvoie true au clic.
bool StateButton(const char* id, const char* label, bool on, ImU32 onColor, float size = 0.f);
// Même bouton, de taille libre (rangées de boutons du Channel). Le libellé peut être une icône.
bool ToggleButton(const char* id, const char* label, bool on, ImU32 onColor, ImVec2 size, const char* tooltip = nullptr);

// Fond clair (piste sélectionnée, comme Cubase) : les widgets des en-têtes passent en encre sombre.
// À activer avant de dessiner la piste, à désactiver après.
void SetLightBackground(bool on);
bool LightBackground();

// Cadre de groupe des en-têtes de pistes (Cubase : [M S], [volume], [● haut-parleur], [R W]).
// bodyBg = fond sur lequel le cadre est posé (il en dérive ses teintes).
void GroupFrame(ImVec2 a, ImVec2 b, ImU32 bodyBg);
// Bouton plat, posé dans un GroupFrame : rien derrière au repos, rempli de onColor quand actif.
bool FlatToggle(const char* id, const char* label, bool on, ImU32 onColor, ImVec2 size, const char* tooltip = nullptr);

// Fader horizontal. value01 : 0..1 dans la courbe de fader de REAPER.
// resetValue01 : valeur rendue au double-clic ou à Alt+clic.
bool HFader(const char* id, float* value01, float width, float resetValue01, ImU32 fill);

// Mini-slider de volume des pistes, style Cubase : petit triangle, ligne fine, curseur rond.
// Mêmes gestes que HFader (glisser relatif, Shift = fin, double-clic / Alt+clic = reset, molette).
bool MiniSlider(const char* id, float* value01, float width, float resetValue01);

// Pan -1..1 (centre au milieu, double-clic = centre).
bool HPan(const char* id, float* pan, float width);

// Pan double (mode « dual pan » de REAPER) : deux poignées L et R sur -1..1, la plage entre elles
// remplie. Glisser une poignée la déplace, glisser entre les deux déplace la plage (Shift = fin),
// double-clic = L100 R100. thin : style de l'Inspector (rail fin, poignées rondes), sinon style du
// Channel (barre épaisse comme HPan).
bool RangePan(const char* id, float* left, float* right, float width, float height, bool thin);

// En-tête de section avec bouton d'activation global à droite (Inserts, Sends).
// power : 1 = allumé (bleu), 0 = éteint. Renvoie 1 si la section a été repliée/dépliée,
// 2 si le bouton d'activation a été cliqué, 0 sinon.
// iconKey : icône de la police Steinberg (« #insertsSec »...) à la place du bouton power, si elle existe
// rightClickTip : non nul = le clic droit sur le bouton d'activation renvoie 3 (texte ajouté à l'info-bulle)
int SectionHeaderPower(const char* label, bool* open, const char* badge, int power, const char* iconKey = nullptr,
                       const char* rightClickTip = nullptr);

// Zones cliquables d'un slot
enum class SlotHit { None, Power, Edit, Name, Menu, SideChain, Pre, Context };

// Slot d'insert façon Cubase : [power][nom................][sc][v]
// state : 0 = vide, 1 = actif (coloré), 2 = bypassé (gris). chainOff : chaîne entière bypassée.
// sidechain : -1 = pas de bouton (plugin sans entrée side-chain), 0 = bouton éteint (visible au
// survol), 1 = side-chain active (orange, comme Cubase).
// Le dernier item soumis est la zone du nom (glisser-déposer, clic droit).
// Voile gris sur une zone désactivée (piste en Disable Track), dessiné par-dessus le contenu
void DisabledVeil(ImVec2 a, ImVec2 b);

// Icône Freeze (flocon de neige), centrée dans le rectangle a-b
void FreezeIcon(ImVec2 a, ImVec2 b, ImU32 color);

SlotHit InsertSlot(const char* id, const char* name, int state, bool chainOff, int slotNumber, int sidechain = -1,
                   ImU32 onColor = 0);   // onColor : couleur « actif » (0 = col::SlotOn)
// Slot d'un groupe d'inserts (M/S Inserts) dessiné comme un en-tête de section : flèche repliée /
// dépliée et nom en gras à gauche, power à droite (menu : clic droit). Renvoie Name ou Power.
SlotHit GroupSlot(const char* id, const char* name, int state, bool chainOff, bool open, ImU32 color);

// Slot de send : [power][nom + niveau en fond.......dB]. Glisser horizontalement sur le
// slot = niveau (Shift = fin), double-clic / Alt+clic = 0 dB. Renvoie Power ou Name (clic),
// *levelChanged passe à true pendant un réglage. Dernier item soumis = la zone du slot.
// Boîte de send façon Cubase : orange post-fader, bleue pré-fader (sendMode 3) ou pré-FX (1), grise
// coupée ; nom au repos, boutons au survol. Renvoie Power, Pre (bascule pré / post), Menu (flèche :
// choix de la destination) ou Context (clic droit sur la boîte). Dernier item soumis = la barre de
// niveau (IsItemDeactivatedAfterEdit : fin d'un réglage).
SlotHit SendSlot(const char* id, const char* name, bool active, float* levelPos, float resetPos,
                 const char* valueText, bool* levelChanged, int sendMode = -1);

// Emplacement de send libre (clic = choisir une destination). Renvoie true au clic.
bool EmptySendSlot(const char* id);

// Hauteur du curseur du fader vertical (la course utile = hauteur - FaderCapHeight()).
float FaderCapHeight();

// Fader vertical façon Cubase : course sombre, rainure fine, curseur ivoire étroit et haut.
// pos 0..1 dans la courbe de fader de REAPER ; dbToPos place les graduations du FADER
// (+12, +6, 0, 5, 10, 15, 20, 30, 40, inf : plage de REAPER). labels = chiffres à droite (inspecteur) ; le mixer n'a que les traits.
bool VFader(const char* id, float* pos, float width, float height, float resetPos, float (*dbToPos)(float),
            bool labels = false);
// Largeur à ajouter au fader pour ses chiffres de graduation
float FaderLabelWidth();

// Échelle du VU-MÈTRE (indépendante de celle du fader, comme Cubase) : 0 dB en haut, -60 dB en bas,
// courbe relevée sur Cubase (0..-24 presque linéaire, puis resserrée vers le bas).
float MeterDbToPos(float db);

// Vu-mètre vertical, une barre par canal (stéréo ou multicanal) ; holds = crêtes maintenues (amplitude).
// Même course que le fader (marge FaderCapHeight()/2 en haut et en bas) pour aligner les dB.
// clipped = indicateur de clip mémorisé (zone rouge allumée jusqu'au clic, voir core/ClipLatch).
void VMeter(const float* peaks, const float* holds, int channels, float width, float height,
            float (*dbToPos)(float), bool clipped = false);

// Remplit une barre de vu-mètre verticale, du bas (yBottom) jusqu'au niveau levelDb, avec les zones
// de couleur du thème. posOf(dB) -> 0..1 sur la course [yBottom, yTop].
void MeterFillV(ImDrawList* dl, float x0, float x1, float yBottom, float yTop, float levelDb, float (*posOf)(float));

// Éditeur des couleurs de vu-mètres (repères en dB, couleur au-dessus / en dessous), comme Cubase.
// Utilisé dans le menu clic droit des vu-mètres et dans la fenêtre Settings.
void MeterColorEditor();
// Clic droit sur le dernier item soumis (un vu-mètre) : ouvre l'éditeur dans une popup.
void MeterContextMenu(const char* popupId);

// Petite boîte de valeur (claire, chiffre en gras, comme Cubase) posée près de anchor (au-dessus,
// à droite), dessinée par-dessus tout (foreground)
void ValueBox(ImVec2 anchor, const char* text);

// Chiffres de graduation du vu-mètre (0, 6, 12... sans signe, comme Cubase), à gauche dans la colonne.
void DbScale(float width, float height, float (*dbToPos)(float));

// Info-bulle comme ImGui::SetTooltip, mais renvoyée à la ligne à la largeur de la fenêtre : une info-bulle
// ne sort pas de la fenêtre (pas de multi-viewport), une longue ligne était coupée dans les panneaux étroits
// (Left Zone). Le texte garde ses retours à la ligne.
void Tooltip(const char* fmt, ...) IM_FMTARGS(1);

// Champ façon Inspector de Cubase : [icône  valeur ............ ▼], fond sombre bordé de gris.
// Plusieurs ValueRow d'affilée se collent (bords partagés). Renvoie true au clic.
// label (facultatif) : libellé grisé après l'icône, la valeur passe alors à droite.
// fill : fond coloré (texte sombre), 0 = champ normal
bool ValueRow(const char* id, const char* icon, const char* value, const char* label = nullptr, bool enabled = true, ImU32 fill = 0);

// Cadre de champ (fond sombre, bord gris), et trait de séparation entre deux lignes d'un cadre
void FieldBox(ImVec2 a, ImVec2 b);
void FieldSeparator(float x0, float x1, float y);

// Slider fin de l'Inspector : rail, partie remplie optionnelle (fill = 0 : aucune), curseur rond blanc.
// Mêmes gestes que HFader (glisser relatif, Shift = fin, double-clic / Alt+clic = reset, molette).
bool LineSlider(const char* id, float* value01, float width, float height, float resetValue01, ImU32 fill);

// Petit texte grisé centré (états vides)
void HintText(const char* text);

// Onglets façon Cubase ; renvoie true si l'onglet courant a changé
bool Tabs(const char* id, const char* const* labels, int count, int* current);

// Grille de boutons façon Cubase : entre Push / Pop, ToggleButton dessine des boutons jointifs à
// angles droits ; ButtonGridFrame trace ensuite les traits noirs et le cadre (cols x rows cases)
void PushButtonGrid();
void PopButtonGrid();
void ButtonGridFrame(ImVec2 pos, ImVec2 size, int cols, int rows);

// Zone de texte multiligne sur une std::string (agrandie à la demande : pas de limite de taille)
bool InputTextMultilineStr(const char* id, std::string* text, ImVec2 size);

} // namespace rvf::ui
