# Contexte de reprise : PyVkGame v2 (pour Heritage of Alkya)

## Objectif général
- **Heritage of Alkya** : un JRPG 2D en Python. Résolution native 1920×1080, tuiles de 32 ou 48 px, cible principale Windows. Le dépôt du jeu est encore vide ; il était dans une VM Linux (`~/Projects/Python/Heritage of Alkya`).
- Avant le jeu, on construit **deux bibliothèques** :
  1. **PyVkGame v2** (graphismes, fenêtre, entrées) : en cours, M0 à M5 faits.
  2. **Une bibliothèque audio séparée** sur un backend bas niveau, publiée sur GitHub. Pas commencée.
- L'ancien PyVkGame (prototype en Python pur) sert seulement de référence. Il est sur la branche `main`.

## Dépôt
- GitHub : `Lightpearl26/PyVkGame`, **branche `v2`**.
- Commits sur v2 :
  - `e3a6c1c` M0 : squelette du build (CMake, scikit-build-core, nanobind) et sonde Vulkan
  - `ea7aadd` M1 : fenêtre, contexte Vulkan, swapchain, boucle de rendu
  - `b9c2c55` M2 : mémoire GPU (VMA), textures bindless, shaders (glslang, cache, réflexion), pipelines
  - `8780ef3` M3 : rendu 2D (canvas logique, sprites en lots, formes, texte FreeType, cibles de rendu)
  - `86e6b5a` M4 : entrées (clavier, souris, manettes, texte), ActionMap, boucle App
  - `4fa911b` M5 : effets et post-traitement, compute et storage textures, rechargement à chaud, Slang/HLSL
  - `3f62c2e` correction du build MSVC, script de test Slang/HLSL, outils `run_checks.py` et `test_gui.bat`
- Identité git : `Lightpearl26 <38223361+Lightpearl26@users.noreply.github.com>`
- La CI GitHub Actions ne démarre pas : le compte GitHub est bloqué pour un problème de facturation. Le code n'est pas en cause.

## Règles de travail (demandées par l'utilisateur)
1. **Ne jamais commiter sans accord explicite.** Avant chaque commit : résumé des changements et résultats des tests (build, Catch2, pytest, exemples), puis attendre le OK.
2. **Mettre à jour le README.md à chaque commit** : fonctionnalités, API, exemples, feuille de route, limites connues.
3. **Ne pousser que sur demande.**
4. L'utilisateur parle français ; le code, les commentaires et le README sont en anglais.

## Architecture (décisions prises)
- Cœur en **C++20** avec une API Python **nanobind** (stable ABI, wheels cp312-abi3). Build avec **scikit-build-core et CMake**. Les dépendances sont téléchargées par FetchContent : Vulkan-Headers 1.4.309, volk, GLFW 3.4, VMA 3.3.0, glslang 15.2.0, SPIRV-Reflect, stb_image, FreeType 2.13.3, Catch2 3.8.1.
- **Vulkan 1.3 minimum** : dynamic rendering, synchronization2, descriptor indexing (bindless), buffer device address, timeline semaphores.
- **SPIR-V est le format pivot.** GLSL est compilé par glslang intégré. Slang et HLSL passent par `slangc`/`dxc` externes (`pyvkgame.compilers`). Les shaders intégrés sont en GLSL, compilés au build.
- **Une seule disposition de ressources** (set 0) :
  - binding 0 : `pvk_textures[]` (toutes les textures, par index) ;
  - binding 1 : `pvk_samplers[6]` (nearest ou linear × clamp, repeat ou mirror) ;
  - binding 2 : `pvk_images[]` (storage textures) ;
  - 128 octets de push constants par draw ;
  - les buffers passent par `buffer_reference` dans les push constants ;
  - pas d'attributs de sommets : les données sont lues dans le shader (`gl_VertexIndex`, `gl_InstanceIndex`).
- Toutes les cibles de rendu, canvas compris, sont en **RGBA8 sRGB**. Le jeu dessine dans un **canvas logique** (par ex. 1920×1080) mis à l'échelle dans la fenêtre (FIT, INTEGER ou STRETCH, avec bandes noires), éventuellement après une chaîne de post-traitement.
- **Sprites** : enregistrements de 64 octets dans un buffer GPU par image. Le vertex shader construit les quads, et chaque suite de sprites part en un seul draw instancié, quelles que soient les textures. Une suite est coupée par un changement de caméra, de mode de mélange ou de cible.
- **Durées de vie** : les ressources ne sont détruites qu'une fois le GPU fini avec elles (suivi par timeline semaphore et file de suppression). Les handles Python restent sûrs après `close()`, et les objets `Texture`, `Buffer` et `Pipeline` ne sont pas copiables.
- **Commandes** : exécutées dans l'ordre de soumission (passes par cible, dispatchs compute, effets), avec barrières automatiques volontairement larges. Il n'y a pas de vrai graphe de frame qui réordonne.
- **Un seul Renderer par processus** : volk garde ses pointeurs de fonctions en variables globales.

## Structure du dépôt
- `src/` : core/ (context, sonde, erreurs), platform/ (window, input), memory/ (gpu, file de suppression), resources/ (resources, slot_table, image_loader), shader/ (glslang, système de shaders, réflexion), pipeline/, render2d/ (scaling, sprite_batch, font), frame/ (swapchain, renderer)
- `bindings/` : bind_core, bind_input, bind_resources, bind_renderer, bind_2d, bind_effects, py_objects.hpp
- `python/pyvkgame/` : `__init__`, actions.py (ActionMap), app.py (App), atlas.py, sprites.py (SPRITE_DTYPE), keys.py, compilers.py, info.py, shaders/ (pyvkgame.hlsl, pyvkgame.slang)
- `shaders/` : include/pyvkgame.glsl ; builtin/ (fullscreen.vert, sprite.vert/.frag, sprite_common.glsl, present.frag)
- `examples/` : clear_color, shader_effect, jrpg_bench (`--screenshot`), square (portage de la démo d'origine), effects (jeu de la vie en compute, étalonnage et CRT, rechargement à chaud)
- `tests/cpp/` : Catch2, 43 tests. `tests/python/` : pytest, 85 tests. Les tests qui ouvrent des fenêtres ne tournent qu'avec `PYVKGAME_GUI_TESTS=1`.
- `tools/` :
  - `test_gui.sh` (Linux, sous Xvfb) et `test_gui.bat` (Windows) : suite complète ;
  - `run_checks.py` : rapport complet dans `reports/<date>/` plus un zip ;
  - `check_shader_compilers.py` : test de bout en bout de Slang et HLSL.

## État actuel
- **VM Linux** (llvmpipe, sans vrai GPU) : M5 compile sans avertissement, 43 tests Catch2 et 85 tests pytest passent, ruff et mypy propres, 0 erreur de validation.
- **Windows** (RTX 5060 Ti, pilote NVIDIA 610.88, Vulkan 1.4.341, Python 3.13.3, Build Tools VS 2026 v18, Vulkan SDK dans `A:\AppData\Vulkan`) : **tout vérifié le 2026-11-29.**
  - Build MSVC sans avertissement ; Catch2 43/43 ; pytest 82 réussis + 3 ignorés ; ruff et mypy propres ; validation : 0 erreur.
  - **Slang et HLSL passent le test de bout en bout** avec les vrais `slangc` et `dxc` du SDK.
  - Bench 1080p : environ 1660 FPS, 0,08 ms Python, 0,15 ms d'envoi, 6090 sprites en 2 draw calls.
  - Corrections pour Windows :
    - `/utf-8` pour MSVC ;
    - les messages du chargeur Vulkan (couches implicites d'outils comme Medal ou Overwolf) ne comptent plus comme erreurs de validation ;
    - `Window(decorated=...)` et `App.decorated`, car Windows impose environ 120 px de largeur minimale aux fenêtres décorées ;
    - les tests ignorent les vraies manettes ;
    - les fixtures ferment le Renderer avant leur `assert`.
- Compiler hors « Developer Command Prompt » : appeler d'abord `A:\Applications\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat`. Un terminal ouvert avant l'installation du SDK ne voit pas `VULKAN_SDK`.
- Écueil MSVC déjà rencontré : convertir un accesseur nanobind (`obj.attr(...)`, `dict[...]`) directement en `nb::list` ou en type de retour déduit. Il faut passer par un `nb::object` explicite, puis `nb::cast<nb::list>`.

## Vérifications en attente
1. Une vraie manette (`examples\square.py`) : une manette est branchée sur le PC Windows, mais seul le test automatique (qui l'ignore) a tourné.
2. F11 puis retour en fenêtré (`examples\clear_color.py`) : sous X11/GNOME, la fenêtre revenait 37 px trop courte. À revérifier sous Windows.
3. Le rechargement à chaud en conditions réelles (`examples\effects.py` en modifiant `examples\shaders\crt.frag`).

## Feuille de route
- **M6 (suivant)** : extras RTX.
  - Module DLSS/Streamline optionnel, pour Windows. Le pont natif du prototype est sur `main` (`include/src/pyvkgame_streamline_native.cpp`, `video/upscaler_backend.py`).
  - Bases du ray tracing : la RTX 5060 Ti expose `ray_tracing_pipeline`, `acceleration_structure` et `ray_query`.
- Ensuite : la bibliothèque audio (backend bas niveau, à créer), puis l'architecture du jeu Heritage of Alkya (scènes, cartes Tiled, entités, événements, dialogues, menus, combats, données, sauvegardes).

## Rappels techniques
- Sous Linux/VM, toujours lancer les fenêtres de test **dans Xvfb** avec `-noreset`. Deux crashs de GNOME Shell ont déjà eu lieu avec des fenêtres de test, et sans `-noreset` Xvfb refuse aléatoirement les reconnexions. Sous Windows, aucune précaution : les fenêtres s'ouvrent sur le bureau.
- Variables d'environnement :
  - `PYVKGAME_VALIDATION=1|0`, `PYVKGAME_DEVICE=<index|nom>`, `PYVKGAME_GLFW_PLATFORM=x11|wayland|win32` ;
  - `PYVKGAME_CACHE_DIR` (par défaut `%LOCALAPPDATA%\pyvkgame\cache`) ;
  - `PYVKGAME_SLANGC`, `PYVKGAME_DXC` ;
  - `PYVKGAME_GUI_TESTS=1`, `PYVKGAME_CHECK_TRACEBACK=1`.
- Build Debug (validation activée par défaut) : `pip install . -Ccmake.build-type=Debug`.
- Tests C++ : `cmake -S . -B build/dev -G Ninja -DPYVKGAME_BUILD_TESTS=ON`, puis `cmake --build build/dev` et `ctest --test-dir build/dev`. Sous Windows sans Ninja, retirer `-G Ninja` et ajouter `-C Release` au build et à ctest.
