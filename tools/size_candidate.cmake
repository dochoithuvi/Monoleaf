# Candidate only: minimize cold screen code, preserving stock optimization
# for reader, rendering, networking, audio and drivers.
# Included at the root after project(), like upstream LTO options.
idf_component_get_property(_monoleaf_main_lib main COMPONENT_LIB)
set(_monoleaf_cold_sources
    "${PROJECT_DIR}/main/ui/apps/assistant/assistant_screen.cc"
    "${PROJECT_DIR}/main/ui/apps/settings/settings_about_tab.cc"
    "${PROJECT_DIR}/main/ui/apps/settings/settings_kosync_tab.cc"
    "${PROJECT_DIR}/main/ui/apps/settings/settings_screen.cc"
    "${PROJECT_DIR}/main/ui/apps/cloud/cloud_screen.cc")
foreach(_source IN LISTS _monoleaf_cold_sources)
    if(NOT EXISTS "${_source}")
        message(FATAL_ERROR "Monoleaf size candidate source missing: ${_source}")
    endif()
endforeach()
set_property(SOURCE ${_monoleaf_cold_sources} TARGET_DIRECTORY ${_monoleaf_main_lib}
             APPEND PROPERTY COMPILE_OPTIONS -Oz)
message(STATUS "Monoleaf size candidate: -Oz applied to five cold UI sources")
