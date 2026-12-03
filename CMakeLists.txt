cmake_minimum_required(VERSION 3.21)
project(HubPS1 LANGUAGES CXX)

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets)
qt_add_executable(hub-ps1 WIN32 ui/main.cpp ui/cover_flow.cpp)
target_compile_features(hub-ps1 PRIVATE cxx_std_17)
target_link_libraries(hub-ps1 PRIVATE Qt6::Widgets)
qt_add_resources(hub-ps1 "covers"
    PREFIX "/covers"
    BASE "ui/covers"
    FILES ui/covers/1.jpg ui/covers/2.jpg ui/covers/3.jpg ui/covers/4.jpg)
if(MSVC)
    target_compile_options(hub-ps1 PRIVATE /utf-8)
endif()

# A alteração do worker também atualiza a cópia sem recompilar o C++.
add_custom_target(sync-worker ALL
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/hub_service.py"
        "$<TARGET_FILE_DIR:hub-ps1>/hub_service.py"
    DEPENDS hub-ps1
    VERBATIM)
