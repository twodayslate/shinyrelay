cmake_minimum_required(VERSION 3.22)

idf_component_register(SRCS "gbmode.c" "gbmode_store.c"
                    INCLUDE_DIRS "."
                    PRIV_REQUIRES nvs_flash settings common)
