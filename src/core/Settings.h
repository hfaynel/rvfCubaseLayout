#pragma once
// Réglages globaux de rvfCubaseLayout (mémorisés dans les ExtState de REAPER).
namespace rvf::settings {

// Taille de l'interface, multipliée par l'échelle DPI de Windows (1.0 = taille normale).
float UiScale();
void  SetUiScale(float scale);   // bornée à 0.75 .. 2.0

// Vu-mètres qui suivent le nombre de canaux des pistes : plus de 2 canaux = « multichannel peaks »,
// 2 canaux = « stereo peaks » (activé par défaut ; les modes RMS / LUFS ne sont jamais touchés).
// Taille propre à la MixConsole (multipliée par UiScale), 0.5 .. 1.5, 0.75 par défaut
float MixScale();
void  SetMixScale(float scale);

bool MeterFollowsChannels();
void SetMeterFollowsChannels(bool on);

// Formes d'onde des items : contour façon Cubase (par défaut : trait sombre, intérieur de la couleur de la
// piste, plus vif) ou pleines (teinte sombre)
bool DoubleClickEdits();             // double-clic sur un item = notre éditeur (tant que Tracks + Timeline est ouverte)
void SetDoubleClickEdits(bool on);
bool WaveformOutline();
void SetWaveformOutline(bool on);

} // namespace rvf::settings
