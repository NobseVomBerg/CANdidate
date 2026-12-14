cmake_minimum_required(VERSION 3.22)

set(CANDIDATE_APP fw)
include(${CMAKE_CURRENT_LIST_DIR}/../cmake/candidate.cmake)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(candidate_fw)
