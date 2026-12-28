cmake_minimum_required(VERSION 3.22)
project(checkprobe C)

add_library(checkprobe SHARED checkprobe.c)
target_link_libraries(checkprobe log)
