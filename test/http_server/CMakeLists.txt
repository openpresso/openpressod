find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(grpc_web_proxy CONFIG REQUIRED)

add_executable(http_server_test_fixture http_server_test_fixture.cpp)
target_link_libraries(http_server_test_fixture PRIVATE openpressod_objects grpcwebproxy::grpc_web_proxy libopenpresso_mock)
openpressod_targets_compile_warnings(http_server_test_fixture)
append_targets_to_clang_format_list(http_server_test_fixture)

add_test(NAME HttpServer.Integration
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/http_server_test.py $<TARGET_FILE:http_server_test_fixture>)
set_tests_properties(HttpServer.Integration PROPERTIES TIMEOUT 60)
