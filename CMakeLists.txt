cmake_minimum_required(VERSION 3.10)
project(pin_ref_template C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# 启用所有警告
add_compile_options(-Wall)

# 查找 pthread
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)

add_executable(pin_ref_template pin_ref_template.c)
target_link_libraries(pin_ref_template PRIVATE Threads::Threads)
