cmake_minimum_required(VERSION 3.24)
project(WorkspaceMacNotificationTest LANGUAGES CXX OBJCXX)
enable_testing()
find_package(Qt6 6.10 REQUIRED COMPONENTS Core)
add_executable(native-macos-notifications-test notification-test.mm ../../src/native-notifications-macos.mm)
set_target_properties(native-macos-notifications-test PROPERTIES
    OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED YES)
target_compile_options(native-macos-notifications-test PRIVATE -fobjc-arc)
target_compile_definitions(native-macos-notifications-test PRIVATE WORKSPACE_NATIVE_MAC_NOTIFICATIONS_TEST)
target_include_directories(native-macos-notifications-test PRIVATE ../../src)
target_link_libraries(native-macos-notifications-test PRIVATE
    Qt6::Core "-framework Foundation" "-framework CoreFoundation" "-framework UserNotifications")
add_test(NAME macos-notification-transport COMMAND native-macos-notifications-test)
set_tests_properties(macos-notification-transport PROPERTIES TIMEOUT 20)
