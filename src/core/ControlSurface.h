#pragma once
#include "core/ReaperApi.h"
#include "core/ClipLatch.h"
#include "core/Touch.h"
#include <cstdint>

namespace rvf {

// Surface de contrôle invisible : REAPER nous notifie de chaque changement
// (volume, sélection, liste de pistes, FX...). On s'en sert pour savoir
// quand redessiner, au lieu de tout relire en boucle quand rien ne bouge.
class ControlSurface : public IReaperControlSurface
{
public:
    const char* GetTypeString() override   { return ""; }   // vide = n'apparaît pas dans les préférences
    const char* GetDescString() override   { return "rvfStudio"; }
    const char* GetConfigString() override { return ""; }

    void SetTrackListChange() override                       { bump(); }
    void SetSurfaceVolume(MediaTrack*, double) override      { bump(); }
    void SetSurfacePan(MediaTrack*, double) override         { bump(); }
    void SetSurfaceMute(MediaTrack*, bool) override          { bump(); }
    void SetSurfaceSelected(MediaTrack*, bool) override      { bump(); }
    void SetSurfaceSolo(MediaTrack*, bool) override          { bump(); }
    void SetSurfaceRecArm(MediaTrack*, bool) override        { bump(); }
    void SetTrackTitle(MediaTrack*, const char*) override    { bump(); }
    void SetAutoMode(int) override                           { bump(); }
    void OnTrackSelection(MediaTrack*) override              { bump(); }
    int  Extended(int call, void*, void*, void*) override
    {
        if (call == CSURF_EXT_SUPPORTS_EXTENDED_TOUCH) return 1;   // GetTouchState aussi pour la largeur (2)
        bump();
        return 0;
    }

    // Automation Touch : REAPER demande si un contrôle est touché (0 volume, 1 pan, 2 largeur). La souris
    // tient un de nos faders / pans : REAPER écrit l'automation tant qu'il est tenu, puis la relâche
    // (comme un fader motorisé).
    bool GetTouchState(MediaTrack* tr, int isPan) override
    {
        return touch::IsHeld(tr, isPan);
    }

    // ~30 fois par seconde : indicateurs de clip mémorisés de toutes les pistes
    void Run() override                                      { if (clip::Poll()) bump(); }

    static uint64_t Generation() { return s_generation; }

private:
    static void bump() { ++s_generation; }
    static inline uint64_t s_generation = 1;
};

} // namespace rvf
