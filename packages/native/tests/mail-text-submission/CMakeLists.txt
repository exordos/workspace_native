# Focused standalone harness until the prototype is wired to Native.
# cmake -S packages/native/tests/mail-text-submission -B build/mail-text-submission
# cmake --build build/mail-text-submission
# ctest --test-dir build/mail-text-submission --output-on-failure
cmake_minimum_required(VERSION 3.24)
project(NativeMailSubmissionHarness LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
include(CTest)
find_package(Qt6 6.10 REQUIRED COMPONENTS Core Network WebSockets Test)
set(native "${CMAKE_CURRENT_SOURCE_DIR}/../..")
add_executable(mail-text-submission-test "${native}/tests/mail-text-submission-test.cpp"
    "${native}/src/mail-text-submission.cpp" "${native}/src/api-client.cpp")
target_include_directories(mail-text-submission-test PRIVATE "${native}/src")
target_link_libraries(mail-text-submission-test PRIVATE Qt6::Core Qt6::Network Qt6::WebSockets Qt6::Test)
add_test(NAME mail-text-submission COMMAND mail-text-submission-test)
set_tests_properties(mail-text-submission PROPERTIES TIMEOUT 20)
