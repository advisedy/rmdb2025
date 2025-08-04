cmake_minimum_required(VERSION 3.16)
project(RMDB)

set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

#if(NOT CMAKE_BUILD_TYPE)
#    set(CMAKE_BUILD_TYPE Release)
#endif()
#
## 针对不同构建类型设置编译选项
#string(TOUPPER "${CMAKE_BUILD_TYPE}" BUILD_TYPE_UPPER)
#if(BUILD_TYPE_UPPER STREQUAL "RELEASE")
#    # 设置 -O2 优化
#    add_compile_options(-O2)
#
#    # 如果使用 MSVC 编译器
#    if(MSVC)
#        add_compile_options(/O2)
#    endif()
#elseif(BUILD_TYPE_UPPER STREQUAL "DEBUG")
#    # 调试模式的选项
#    add_compile_options(-g)
#endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_FLAGS "-Wall -O0 -g -ggdb3")
# set(CMAKE_CXX_FLAGS "-Wall -O3")

set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -O0 -g")
set(CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG} -O0 -g")


enable_testing()
add_subdirectory(src)
add_subdirectory(deps)
