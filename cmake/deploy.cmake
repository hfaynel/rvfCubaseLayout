# Copie la DLL dans UserPlugins sans faire échouer le build si elle est verrouillée (REAPER ouvert).
get_filename_component(name "${SRC}" NAME)
# Ancien nom du projet : la DLL reaper_rvfStudio.dll chargerait les mêmes actions en double
if(EXISTS "${DST}/reaper_rvfStudio.dll")
  file(REMOVE "${DST}/reaper_rvfStudio.dll")
  if(EXISTS "${DST}/reaper_rvfStudio.dll")
    message(WARNING "rvfCubaseLayout: remove the old reaper_rvfStudio.dll from ${DST} by hand (is REAPER running?)")
  else()
    message(STATUS "rvfCubaseLayout: removed the old reaper_rvfStudio.dll")
  endif()
endif()
# Extension sous son ancien nom déjà installée : mêmes actions en double, on ne copie rien et on ne la supprime pas
if(EXISTS "${DST}/reaper_rvfReaperLayout.dll" OR EXISTS "${DST}/reaper_rvfReaperLayout.dylib")
  message(WARNING "${name}: not copied, reaper_rvfReaperLayout is already in ${DST} (same actions)")
  return()
endif()
# macOS : un .dylib chargé par REAPER ne doit pas être réécrit en place (pages signées : REAPER planterait) ;
# on le supprime d'abord, REAPER garde l'ancien en mémoire jusqu'à sa fermeture
if(APPLE AND EXISTS "${DST}/${name}")
  execute_process(COMMAND "${CMAKE_COMMAND}" -E compare_files "${SRC}" "${DST}/${name}" RESULT_VARIABLE same OUTPUT_QUIET ERROR_QUIET)
  if(NOT same EQUAL 0)
    file(REMOVE "${DST}/${name}")
  endif()
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${SRC}" "${DST}/${name}"
                RESULT_VARIABLE res ERROR_QUIET OUTPUT_QUIET)
if(res EQUAL 0)
  message(STATUS "${name}: copied to ${DST}")
else()
  message(WARNING "${name}: could not copy it to ${DST} (is REAPER running?). "
                  "Close REAPER and build again, or copy the DLL from the build folder by hand.")
endif()
