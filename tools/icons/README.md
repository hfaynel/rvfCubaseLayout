# Icônes rvf

Police d'icônes de rvfCubaseLayout (style « Bloc précis »), intégrée à la DLL (`src/ui/RvfIconsData.h`).

| Fichier | Rôle |
|---|---|
| `svg/<nom>.svg` | La source : une icône par fichier, grille 20 × 20. |
| `codepoints.json` | Icône → code(s) dans la police ; `unitsPerGrid` = taille des icônes dans l'em. |
| `build_icons_font.py` | Construit `rvfIcons.ttf` et, avec `--header`, `src/ui/RvfIconsData.h`. |
| `rvfIcons.ttf` | La police construite. |

## Modifier ou ajouter une icône

1. Modifier ou créer `svg/<nom>.svg` : grille 20 × 20, contenu dans [1, 19] ; pleins avec
   `fill-rule="evenodd"` (un sous-chemin imbriqué fait un creux) ; traits seulement si nécessaire ;
   coordonnées sur les pixels ou les demi-pixels.
2. Nouvelle icône : l'ajouter à `codepoints.json` (code rvf libre dans la plage U+EF00) et à la table rvf
   de `theme::ExternalGlyph` (`src/ui/Theme.cpp`).
3. Construire la police et l'en-tête :

   ```
   pip install fonttools skia-pathops
   python tools/icons/build_icons_font.py --header
   ```

   Sans ces modules, `--header-only` régénère seulement l'en-tête depuis le `rvfIcons.ttf` existant.
4. Recompiler l'extension.

## Tailles

- Dans REAPER, sans rien reconstruire : Settings > Icons > **Icon size** (toutes les icônes) et
  **Button letters** (M, S, R, W, e).
- Dans la police : `unitsPerGrid` de `codepoints.json` (62 aujourd'hui), puis étape 3.
