project(homescreen_foreign_toplevel_ut_test LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(${PROJECT_NAME}
        test_case_foreign_toplevel.cc
        ${CMAKE_SOURCE_DIR}/shell/wayland/foreign_toplevel_client.cc
        ${CMAKE_SOURCE_DIR}/shell/wayland/foreign_toplevel_client_ops.cc
        ${CMAKE_SOURCE_DIR}/shell/wayland/foreign_toplevel_client_confirm.cc
)
target_include_directories(${PROJECT_NAME} PRIVATE
        ${CMAKE_SOURCE_DIR}/shell
        ${CMAKE_SOURCE_DIR}/shared/include
        ${CMAKE_BINARY_DIR}/shared/include
        ${CMAKE_BINARY_DIR}/shell/wayland-protocols
        ${CMAKE_SOURCE_DIR}/third_party/wayland-cxx-scanner/include
        ${CMAKE_SOURCE_DIR}/third_party/asio/asio/include
        ${CMAKE_SOURCE_DIR}/third_party/spdlog/include
        ${CMAKE_SOURCE_DIR}/third_party/fmt/include
)
target_compile_definitions(${PROJECT_NAME} PRIVATE ASIO_STANDALONE ASIO_NO_TYPEID ASIO_NO_DEPRECATED ASIO_DISABLE_HANDLER_TYPE_REQUIREMENTS FMT_HEADER_ONLY)
target_link_libraries(${PROJECT_NAME} gtest_main gtest wayland-client ihs_shared)
include(GoogleTest)
gtest_discover_tests(${PROJECT_NAME})
