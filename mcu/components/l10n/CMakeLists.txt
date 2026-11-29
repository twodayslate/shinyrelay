cmake_minimum_required(VERSION 3.22)

# lane jpmenu1: the string tables and the font subsets are generated at build time from lang/*.tsv and the languages' BDF
# fonts (tools/gen_l10n.py): adding a string or a language needs no other build step.
set(L10N_GEN "${CMAKE_CURRENT_BINARY_DIR}/l10n_gen.c")

idf_component_register(SRCS "l10n.c" "${L10N_GEN}"
                    INCLUDE_DIRS "."
                    PRIV_REQUIRES fonts
                    REQUIRES lvgl)

if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    file(GLOB L10N_LANG_FILES "${CMAKE_CURRENT_LIST_DIR}/lang/*.tsv")
    file(GLOB L10N_FONT_FILES "${CMAKE_CURRENT_LIST_DIR}/fonts/*.bdf")
    add_custom_command(
        OUTPUT "${L10N_GEN}"
        COMMAND python3 "${CMAKE_CURRENT_LIST_DIR}/tools/gen_l10n.py" "${L10N_GEN}"
        DEPENDS ${L10N_LANG_FILES} ${L10N_FONT_FILES}
                "${CMAKE_CURRENT_LIST_DIR}/tools/gen_l10n.py" "${CMAKE_CURRENT_LIST_DIR}/tools/l10n_lang.py" "${CMAKE_CURRENT_LIST_DIR}/tools/textfont.py"
        COMMENT "l10n: string tables and font subsets"
        VERBATIM)
    # a new .tsv or font file is found when cmake runs again (idf.py reconfigure, or touching this file)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${L10N_LANG_FILES} ${L10N_FONT_FILES})
endif()
