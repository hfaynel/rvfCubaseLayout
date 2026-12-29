cmake_minimum_required(VERSION 3.20)
# macOS (docs/MAC.md) : dylib universelle arm64 + x86_64, réglée avant project()
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
  set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "Architectures macOS")
  set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "macOS minimum")
endif()
project(rvfCubaseLayout VERSION 0.8 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT WIN32 AND NOT APPLE)
  message(FATAL_ERROR "rvfCubaseLayout cible Windows (D3D11) et macOS (Metal + SWELL).")
endif()
if(APPLE)
  enable_language(OBJCXX)
endif()

include(FetchContent)

# --- Dear ImGui ---------------------------------------------------------------
FetchContent_Declare(imgui
  GIT_REPOSITORY https://github.com/ocornut/imgui.git
  GIT_TAG        v1.91.9
  GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(imgui)

# --- REAPER SDK (seuls les headers sdk/ sont utiles sous Windows) ---------------
FetchContent_Declare(reaper_sdk
  GIT_REPOSITORY https://github.com/justinfrankel/reaper-sdk.git
  GIT_TAG        main
  GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(reaper_sdk)

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

# --- WDL / SWELL (macOS) : émulation Win32 de Cockos, fournie par REAPER (swell-modstub) -------
if(APPLE)
  FetchContent_Declare(wdl
    GIT_REPOSITORY https://github.com/justinfrankel/WDL.git
    GIT_TAG        main
    GIT_SHALLOW    TRUE
    SOURCE_SUBDIR  cmake-none)   # sources seulement : WDL n'a pas de CMakeLists
  FetchContent_MakeAvailable(wdl)
  set(SWELL_DIR ${wdl_SOURCE_DIR}/WDL/swell)
endif()

add_library(imgui_lib STATIC
  ${imgui_SOURCE_DIR}/imgui.cpp
  ${imgui_SOURCE_DIR}/imgui_draw.cpp
  ${imgui_SOURCE_DIR}/imgui_tables.cpp
  ${imgui_SOURCE_DIR}/imgui_widgets.cpp
  ${imgui_SOURCE_DIR}/imgui_demo.cpp)
if(WIN32)
  target_sources(imgui_lib PRIVATE
    ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp)
else()
  # macOS : rendu Metal ; les entrées passent par les messages SWELL (platform/DockWindow.cpp)
  target_sources(imgui_lib PRIVATE ${imgui_SOURCE_DIR}/backends/imgui_impl_metal.mm)
  set_source_files_properties(${imgui_SOURCE_DIR}/backends/imgui_impl_metal.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
endif()
# SYSTEM : les avertissements des bibliothèques tierces ne polluent pas notre build
target_include_directories(imgui_lib SYSTEM PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_compile_definitions(imgui_lib PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS UNICODE _UNICODE)

# --- Code commun : fenêtres dockables ImGui + D3D11, thème, widgets, API REAPER, journal de crash ----
add_library(rvf_ui STATIC
  src/core/Host.cpp
  src/core/ReaperApi.cpp
  src/platform/DockWindow.cpp
  src/ui/Theme.cpp
  src/ui/Widgets.cpp
  src/ui/EditorToolbar.cpp)
target_include_directories(rvf_ui PUBLIC src)
target_include_directories(rvf_ui SYSTEM PUBLIC ${reaper_sdk_SOURCE_DIR}/sdk)
target_compile_definitions(rvf_ui PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
if(WIN32)
  target_sources(rvf_ui PRIVATE src/core/CrashLog.cpp src/platform/D3D.cpp)
  target_link_libraries(rvf_ui PUBLIC imgui_lib d3d11 dxgi d3dcompiler dwmapi comctl32 dbghelp)
else()
  # macOS : SWELL fourni par REAPER (swell-modstub), en-têtes Windows remplacés par platform/mac/include
  # (windows.h -> swell.h + platform/mac/WinCompat.h), rendu Metal (platform/mac/Metal.mm)
  target_sources(rvf_ui PRIVATE
    src/platform/mac/Metal.mm
    src/platform/mac/WinCompat.mm
    src/platform/mac/MacExtras.mm
    src/platform/mac/CrashLog_mac.cpp
    ${SWELL_DIR}/swell-modstub.mm)
  set_source_files_properties(src/platform/mac/Metal.mm src/platform/mac/MacExtras.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
  # Pointeurs SWELL en coordonnées écran renommés comme dans notre code (platform/mac/SwellRename.h)
  set_source_files_properties(${SWELL_DIR}/swell-modstub.mm PROPERTIES COMPILE_OPTIONS
    "-include;${CMAKE_CURRENT_SOURCE_DIR}/src/platform/mac/SwellRename.h;-Wno-sign-compare")
  target_include_directories(rvf_ui BEFORE PUBLIC src/platform/mac/include)
  target_include_directories(rvf_ui SYSTEM PUBLIC ${SWELL_DIR} ${wdl_SOURCE_DIR}/WDL ${wdl_SOURCE_DIR})
  target_compile_definitions(rvf_ui PUBLIC SWELL_PROVIDED_BY_APP)
  target_link_libraries(rvf_ui PUBLIC imgui_lib
    "-framework Cocoa" "-framework Metal" "-framework QuartzCore" "-framework CoreText" "-framework Carbon")
endif()

# --- Lecture des sessions Pro Tools (.ptx) : C++ pur, sans REAPER ni ImGui --------------------------
add_library(ptx_core STATIC
  src/ptx/PtxReader.cpp
  src/ptx/Arrange.cpp
  src/ptx/RppWriter.cpp)
target_include_directories(ptx_core PUBLIC src)
target_compile_definitions(ptx_core PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)

# --- L'extension ----------------------------------------------------------------
add_library(reaper_rvfCubaseLayout SHARED
  src/main.cpp
  src/core/ActionLookup.cpp
  src/core/ChunkUtil.cpp
  src/core/Guids.cpp
  src/core/PathUtil.cpp
  src/core/AudioIO.cpp
  src/core/AudioPerf.cpp
  src/core/DelayComp.cpp
  src/core/ExportMix.cpp
  src/core/ChannelEq.cpp
  src/core/ExtData.cpp
  src/core/MidiCache.cpp
  src/core/ShapeLogic.cpp
  src/core/ShapeStore.cpp
  src/core/AutoItems.cpp
  src/core/Modulators.cpp
  src/core/AutoQuantize.cpp
  src/core/LinkGroups.cpp
  src/core/ProjectBundle.cpp
  src/core/ReaperModulation.cpp
  src/views/ShapesView.cpp
  src/views/ArrangeAutoItems.cpp
  src/core/ClipLatch.cpp
  src/core/Hitpoints.cpp
  src/core/Settings.cpp
  src/core/SlotLogic.cpp
  src/core/FxSlots.cpp
  src/core/InsertPresets.cpp
  src/core/RemoveSilence.cpp
  src/core/MsRack.cpp
  src/platform/ReaperWindows.cpp
  src/views/TrackUtil.cpp
  src/views/FxChainUI.cpp
  src/views/ChannelPane.cpp
  src/views/InspectorPane.cpp
  src/views/LeftZoneView.cpp
  src/views/TrackLayout.cpp
  src/views/TrackHeaders.cpp
  src/views/Automation.cpp
  src/views/TempoMap.cpp
  src/views/SettingsView.cpp
  src/views/TransportView.cpp
    src/views/MixConsoleView.cpp
    src/views/VisibilityPane.cpp
    src/views/FxPickerView.cpp
  src/views/PeaksCache.cpp
  src/views/LowerZone.cpp
  src/views/AudioConnectionsView.cpp
  src/views/ToolbarView.cpp
  src/core/MouseTools.cpp
  src/core/InstrumentOutputs.cpp
  src/views/AddTrackView.cpp
  src/core/SideChain.cpp
  src/core/VariAudio.cpp
  src/views/SideChainView.cpp
  src/views/FreezeDialog.cpp
  src/views/HubView.cpp
  src/views/DelayCompView.cpp
  src/views/AutoFadesView.cpp
  src/views/ModulatorsView.cpp
  src/views/ExportView.cpp
  src/views/PaletteView.cpp
  src/views/RemoveSilenceView.cpp
  src/views/ChannelEqView.cpp
  src/core/DawProjectImport.cpp
  src/core/PtxImport.cpp
  src/views/MidiEditor.cpp
  src/views/MidiPreview.cpp
  src/views/DrumMap.cpp
  src/views/ArrangeView.cpp)

target_link_libraries(reaper_rvfCubaseLayout PRIVATE rvf_ui ptx_core)
set_target_properties(reaper_rvfCubaseLayout PROPERTIES PREFIX "")   # reaper_rvfCubaseLayout.dll / .dylib
if(APPLE)
  # Seul le point d'entrée de REAPER (et celui de SWELL) est exporté
  set_target_properties(reaper_rvfCubaseLayout PROPERTIES SUFFIX ".dylib")
  set_target_properties(reaper_rvfCubaseLayout rvf_ui ptx_core imgui_lib PROPERTIES
    CXX_VISIBILITY_PRESET hidden OBJCXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
  foreach(t reaper_rvfCubaseLayout rvf_ui ptx_core)
    target_compile_options(${t} PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
  endforeach()
  # Signature ad hoc (pas de compte Apple Developer) : suffisante pour une dylib chargée par REAPER
  add_custom_command(TARGET reaper_rvfCubaseLayout POST_BUILD
    COMMAND codesign --force --sign - $<TARGET_FILE:reaper_rvfCubaseLayout>
    COMMENT "Signature ad hoc de reaper_rvfCubaseLayout.dylib")
endif()

set(RVF_TARGETS reaper_rvfCubaseLayout)

if(MSVC)
  # /external:W0 : aucun avertissement pour les en-têtes SYSTEM (SDK REAPER, ImGui)
  foreach(t ${RVF_TARGETS} rvf_ui ptx_core)
    target_compile_options(${t} PRIVATE /W4 /permissive- /utf-8 /external:W0 $<$<CONFIG:Release>:/Zi>)
  endforeach()
  foreach(t ${RVF_TARGETS})
    target_link_options(${t} PRIVATE $<$<CONFIG:Release>:/DEBUG /OPT:REF /OPT:ICF /INCREMENTAL:NO /PDBALTPATH:%_PDB%>)   # pas de chemin de compilation dans la DLL
  endforeach()
  target_compile_options(imgui_lib PRIVATE /utf-8)
  set_property(TARGET ${RVF_TARGETS} rvf_ui ptx_core imgui_lib PROPERTY
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")   # pas de dépendance au runtime VC
  # Symboles (.pdb à côté de la DLL du dossier build) pour lire les crashs (.dmp, offset du log) ;
  # /OPT:REF /OPT:ICF gardent le même code qu'un Release sans symboles
  target_compile_options(imgui_lib PRIVATE $<$<CONFIG:Release>:/Zi>)
endif()

# Tests de la lecture des .ptx, à la demande : cmake --build build --config Release --target ptx_tests
#   ptx_tests                      cas synthétiques, fichiers abîmés
#   ptx_tests session.ptx [x.rpp]  contenu lu d'une vraie session
add_executable(ptx_tests EXCLUDE_FROM_ALL tests/ptx/main.cpp)
if(MSVC)
  target_compile_options(ptx_tests PRIVATE /W4 /permissive- /utf-8)
endif()
target_link_libraries(ptx_tests PRIVATE ptx_core)

# Copie automatique dans UserPlugins. Si REAPER est ouvert, la DLL est verrouillée : on affiche
# un avertissement au lieu de faire échouer le build (la DLL compilée reste dans build/).
if(APPLE)
  set(RVF_USERPLUGINS "$ENV{HOME}/Library/Application Support/REAPER/UserPlugins" CACHE PATH "Dossier UserPlugins de REAPER")
else()
  set(RVF_USERPLUGINS "$ENV{APPDATA}/REAPER/UserPlugins" CACHE PATH "Dossier UserPlugins de REAPER")
endif()
option(RVF_DEPLOY "Copier la DLL dans UserPlugins après le build" OFF)
if(RVF_DEPLOY AND EXISTS "${RVF_USERPLUGINS}")
  foreach(t ${RVF_TARGETS})
    add_custom_command(TARGET ${t} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -DSRC=$<TARGET_FILE:${t}> -DDST=${RVF_USERPLUGINS}
              -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/deploy.cmake
      COMMENT "Copie de ${t} vers ${RVF_USERPLUGINS}")
  endforeach()
endif()

# Installeur (Inno Setup 6, installer/rvfCubaseLayout.iss), construit à la demande :
#   cmake --build build --config Release --target installer
# -> dist\rvfCubaseLayout_setup_<version>.exe. Ignoré si Inno Setup n'est pas installé.
if(WIN32)
find_program(RVF_ISCC ISCC
  PATHS "C:/Program Files (x86)/Inno Setup 6" "C:/Program Files/Inno Setup 6"
        "$ENV{LOCALAPPDATA}/Programs/Inno Setup 6")
if(RVF_ISCC)
  add_custom_target(installer
    COMMAND "${RVF_ISCC}" /Q
            "/DAppVersion=${PROJECT_VERSION}"
            "/DOutDir=${CMAKE_CURRENT_SOURCE_DIR}/dist"
            "/DSrcDir=${CMAKE_CURRENT_SOURCE_DIR}"
            "/DLayoutDll=$<TARGET_FILE:reaper_rvfCubaseLayout>"
            "${CMAKE_CURRENT_SOURCE_DIR}/installer/rvfCubaseLayout.iss"
    COMMENT "Installeur rvfCubaseLayout (Inno Setup) dans dist/"
    VERBATIM)
  add_dependencies(installer reaper_rvfCubaseLayout)
else()
  message(STATUS "Inno Setup 6 introuvable : pas de cible « installer »")
endif()
endif()   # WIN32 : installeur
