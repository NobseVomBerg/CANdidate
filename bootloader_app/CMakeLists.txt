cmake_minimum_required(VERSION 3.22)

set(CANDIDATE_APP bl)
include(${CMAKE_CURRENT_LIST_DIR}/../cmake/candidate.cmake)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(candidate_bl)