# Size check of the app image against its own partition (docs/architecture.md section 3).
#
# The IDF checks an app against all app partitions: it fails only when none can take the image and warns as soon as
# the smallest one (factory, 512 kB) cannot, also for the FW, which lives in a 1.5 MB slot. Here the app's own
# partition decides: CANDIDATE_APP_PARTITION from cmake/candidate.cmake (BL: factory, FW: ota_0; ota_1 has the same
# size, tests/test_repo.py).
#
# A copy of partition_table_add_check_size_target() of ESP-IDF v6.1.1 (components/partition_table/project_include.cmake)
# that adds this subtype. It replaces the IDF function because this file is included after the IDF one (candidate_common
# requires app_update, which requires partition_table) and before the build creates app_check_size. Compare it with the
# IDF function when the IDF version changes; the build log must name the partition ("Smallest app (ota_0) partition").
function(partition_table_add_check_size_target target_name)
    set(args BINARY_PATH PARTITION_TYPE PARTITION_SUBTYPE)
    set(multi_args DEPENDS)
    cmake_parse_arguments(CMD "" "${args}" "${multi_args}" ${ARGN})

    if(CMD_PARTITION_TYPE STREQUAL "app" AND NOT CMD_PARTITION_SUBTYPE AND CANDIDATE_APP_PARTITION)
        set(CMD_PARTITION_SUBTYPE ${CANDIDATE_APP_PARTITION})
    endif()

    idf_build_get_property(python PYTHON)
    idf_build_get_property(table_bin PARTITION_TABLE_BIN_PATH)
    if(CMD_PARTITION_SUBTYPE)
        set(subtype_arg --subtype ${CMD_PARTITION_SUBTYPE})
    else()
        set(subtype_arg)
    endif()
    set(command ${python} ${PARTITION_TABLE_CHECK_SIZES_TOOL_PATH}
        --offset ${PARTITION_TABLE_OFFSET}
        partition --type ${CMD_PARTITION_TYPE} ${subtype_arg}
        ${table_bin} ${CMD_BINARY_PATH})

    add_custom_target(${target_name} COMMAND ${command} DEPENDS ${CMD_DEPENDS} partition_table_bin)
endfunction()
