 cmake_minimum_required(VERSION 3.16)
 project(RMDB)

 set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
 set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
 set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

 set(CMAKE_CXX_STANDARD 17)
 set(CMAKE_CXX_FLAGS "-Wall -O0 -g -ggdb3")
 # set(CMAKE_CXX_FLAGS "-Wall -O3")

 set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -O0 -g")
 set(CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG} -O0 -g")


 enable_testing()
 add_subdirectory(src)
 add_subdirectory(deps)

 #############################################################################
 # cmake_minimum_required(VERSION 3.16)
 # project(RMDB)

 # # 设置默认构建类型为 Release
 # if(NOT CMAKE_BUILD_TYPE)
 #     set(CMAKE_BUILD_TYPE "Release" CACHE STRING "Build type" FORCE)
 # endif()

 # set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
 # set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
 # set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

 # set(CMAKE_CXX_STANDARD 17)

 # # 修改点1：移除全局优化标志，改为按构建类型设置
 # # set(CMAKE_CXX_FLAGS "-Wall -O0 -g -ggdb3")  # 注释掉这行

 # # 修改点2：为不同构建类型设置不同的优化级别
 # set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -Wall -O0 -g -ggdb3")
 # set(CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG} -O0 -g")

 # # 新增：为Release模式设置O2优化
 # set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -Wall -O2")
 # set(CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS_RELEASE} -O2")

 # # 新增：为RelWithDebInfo模式设置O2优化（带调试信息）
 # set(CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO} -Wall -O2 -g")
 # set(CMAKE_C_FLAGS_RELWITHDEBINFO "${CMAKE_C_FLAGS_RELWITHDEBINFO} -O2 -g")

 # # 新增：为MinSizeRel模式设置优化
 # set(CMAKE_CXX_FLAGS_MINSIZEREL "${CMAKE_CXX_FLAGS_MINSIZEREL} -Wall -Os")
 # set(CMAKE_C_FLAGS_MINSIZEREL "${CMAKE_C_FLAGS_MINSIZEREL} -Os")

 # enable_testing()
 # add_subdirectory(src)
 # add_subdirectory(deps)
 ###############################################################################
 #cmake_minimum_required(VERSION 3.16)
 #project(RMDB)
 #
 ## 设置默认构建类型为 Release
 #if(NOT CMAKE_BUILD_TYPE)
 #    set(CMAKE_BUILD_TYPE "RelWithDebInfo" CACHE STRING "Build type" FORCE)
 #endif()
 #
 #set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
 #set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
 #set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
 #
 #set(CMAKE_CXX_STANDARD 17)
 #set(CMAKE_CXX_STANDARD_REQUIRED ON)
 #
 ## 移除全局优化标志
 ## set(CMAKE_CXX_FLAGS "-Wall -O0 -g -ggdb3")  # 已注释
 #
 ## 为所有模式添加基本警告标志
 #add_compile_options(-Wall -Wextra -Wpedantic)
 #
 ## 优化配置：Debug 模式也使用 O2 优化
 #set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -O2 -g -ggdb3")
 #set(CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG} -O2 -g")
 #
 ## Release 模式使用 O3 优化
 #set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -O3 -flto -DNDEBUG")
 #set(CMAKE_C_FLAGS_RELEASE "${CMAKE_C_FLAGS_RELEASE} -O3 -flto -DNDEBUG")
 #
 ## RelWithDebInfo 模式使用 O3 优化 + 调试信息
 #set(CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO} -O3 -g -flto")
 #set(CMAKE_C_FLAGS_RELWITHDEBINFO "${CMAKE_C_FLAGS_RELWITHDEBINFO} -O3 -g -flto")
 #
 ## MinSizeRel 模式使用 Os 优化
 #set(CMAKE_CXX_FLAGS_MINSIZEREL "${CMAKE_CXX_FLAGS_MINSIZEREL} -Os -flto")
 #set(CMAKE_C_FLAGS_MINSIZEREL "${CMAKE_C_FLAGS_MINSIZEREL} -Os -flto")
 #
 ## 链接时优化 (LTO) 设置
 #include(CheckIPOSupported)
 #check_ipo_supported(RESULT ipo_supported OUTPUT error)
 #if(ipo_supported)
 #    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION TRUE)
 #endif()
 #
 ## 针对特定编译器的高级优化
 #if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
 #    # 添加额外优化选项
 #    add_compile_options(
 #        -march=native      # 使用本地CPU架构优化
 #        -mtune=native      # 针对本地CPU调优
 #        -fno-strict-aliasing
 #        -funroll-loops     # 循环展开
 #    )
 #
 #    # Release 模式额外优化
 #    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} -ffast-math")
 #endif()
 #
 ## 针对 MSVC 的优化
 #if(MSVC)
 #    set(CMAKE_CXX_FLAGS_RELEASE "${CMAKE_CXX_FLAGS_RELEASE} /O2 /Ob2 /fp:fast")
 #    set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} /O2 /Ob1")
 #endif()
 #
 ## PGO 支持（性能导向优化）
 #option(ENABLE_PGO "Enable Profile Guided Optimization" OFF)
 #if(ENABLE_PGO)
 #    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU")
 #        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fprofile-generate")
 #        set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -fprofile-generate")
 #    elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
 #        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fprofile-instr-generate")
 #        set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -fprofile-instr-generate")
 #    elseif(MSVC)
 #        set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} /GL")
 #        set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} /LTCG:PGINSTRUMENT")
 #    endif()
 #endif()
 #
 #enable_testing()
 #add_subdirectory(src)
 #add_subdirectory(deps)