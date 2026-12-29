#pragma once
// Menu Windows natif, ouvert après la frame (deferred) à la position de la souris. Pour les listes
// longues ou les fenêtres trop petites pour un menu ImGui (toolbar, dialogues) : jamais coupé.
// Sous-menus : un élément dont le texte commence par ">" ouvre un sous-menu, "<" le ferme (après
// son dernier élément). "-" = séparateur. align : TPM_TOPALIGN (menu sous la souris) ou
// TPM_BOTTOMALIGN (au-dessus : barre en bas de l'écran).
#include "core/Deferred.h"
#include <windows.h>

#include <functional>
#include <string>
#include <vector>

namespace rvf::ui {

struct MenuItem
{
    std::string text;
    bool checked = false;
    std::function<void()> run;
    bool enabled = true;
};

inline void NativeMenu(HWND owner, std::vector<MenuItem> items, UINT align = TPM_TOPALIGN)
{
    deferred::Post([owner, align, items = std::move(items)] {
        std::vector<HMENU> stack{ CreatePopupMenu() };
        std::vector<std::string> titles;
        for (size_t i = 0; i < items.size(); ++i)
        {
            const MenuItem& it = items[i];
            if (it.text == "-") { AppendMenuA(stack.back(), MF_SEPARATOR, 0, nullptr); continue; }
            if (!it.text.empty() && it.text[0] == '>') { stack.push_back(CreatePopupMenu()); titles.push_back(it.text.substr(1)); continue; }
            if (it.text == "<" && stack.size() > 1)
            {
                HMENU sub = stack.back();
                stack.pop_back();
                AppendMenuA(stack.back(), MF_POPUP, (UINT_PTR)sub, titles.back().c_str());
                titles.pop_back();
                continue;
            }
            AppendMenuA(stack.back(), MF_STRING | (it.checked ? MF_CHECKED : 0) | (it.enabled ? 0 : MF_GRAYED),
                        (UINT_PTR)(i + 1), it.text.c_str());
        }
        while (stack.size() > 1)   // sous-menu non fermé
        {
            HMENU sub = stack.back();
            stack.pop_back();
            AppendMenuA(stack.back(), MF_POPUP, (UINT_PTR)sub, titles.back().c_str());
            titles.pop_back();
        }
        POINT pt;
        GetCursorPos(&pt);
        const int r = (int)TrackPopupMenu(stack[0], TPM_RETURNCMD | TPM_NONOTIFY | align, pt.x, pt.y, 0, owner, nullptr);
        DestroyMenu(stack[0]);
        if (r > 0 && r <= (int)items.size() && items[r - 1].run) items[r - 1].run();
    });
}

} // namespace rvf::ui
