cmake_minimum_required(VERSION 3.20)
project(SpoutNativeRegression LANGUAGES CXX)
if(NOT WIN32 OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "These tests require 64-bit Windows and a D3D-capable GPU.")
endif()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
get_filename_component(SPOUT_REPO "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
foreach(name SpoutSdkSafetyTests SpoutPixelPeer SpoutNotificationTests)
    add_executable(${name} "${name}.cpp")
    target_include_directories(${name} PRIVATE "${SPOUT_REPO}/Source/SpoutPlugin/Private" "${SPOUT_REPO}/Source/ThirdParty/Spout/include")
    target_link_libraries(${name} PRIVATE "${SPOUT_REPO}/Source/ThirdParty/Spout/lib/amd64/Spout.lib" d3d11)
    add_custom_command(TARGET ${name} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${SPOUT_REPO}/Source/ThirdParty/Spout/lib/amd64/Spout.dll" "$<TARGET_FILE_DIR:${name}>/Spout.dll")
endforeach()
# Engine-free bookkeeping of the asynchronous receive stream (SpoutSlotPool.h). No GPU and no Spout library.
add_executable(SpoutSlotPoolTests SpoutSlotPoolTests.cpp)
target_include_directories(SpoutSlotPoolTests PRIVATE "${SPOUT_REPO}/Source/SpoutPlugin/Private")
# Engine-free completion rules of the shared-slot path (SpoutSlotRules.h). No GPU and no Spout library.
add_executable(SpoutSlotRulesTests SpoutSlotRulesTests.cpp)
target_include_directories(SpoutSlotRulesTests PRIVATE "${SPOUT_REPO}/Source/SpoutPlugin/Private")
# Engine-free bookkeeping of the asynchronous render-target sender (SpoutSendRing.h). No GPU and no Spout library.
add_executable(SpoutSendRingTests SpoutSendRingTests.cpp)
target_include_directories(SpoutSendRingTests PRIVATE "${SPOUT_REPO}/Source/SpoutPlugin/Private")
# Engine-free phases of the viewport check (Tests/SpoutViewportCheckSequence.h). No GPU and no Spout library.
add_executable(SpoutViewportCheckSequenceTests SpoutViewportCheckSequenceTests.cpp)
target_include_directories(SpoutViewportCheckSequenceTests PRIVATE "${SPOUT_REPO}/Source/SpoutPlugin/Private")
# The pixel peer selects its adapter by LUID (--luid) and reads back the one it was made on.
target_link_libraries(SpoutPixelPeer PRIVATE dxgi)
enable_testing()
add_test(NAME SDKOwnershipAndAbandonedMutex COMMAND SpoutSdkSafetyTests)
# Engine-free receive logic (SpoutNotificationState.h) and the bundled SDK's public frame-count calls.
add_test(NAME NotificationState COMMAND SpoutNotificationTests)
add_test(NAME AsyncSlotPoolAndTransferGate COMMAND SpoutSlotPoolTests)
add_test(NAME SharedSlotCompletionRules COMMAND SpoutSlotRulesTests)
add_test(NAME ViewportCheckSequence COMMAND SpoutViewportCheckSequenceTests)
add_test(NAME AsyncSendRing COMMAND SpoutSendRingTests)
set_tests_properties(SDKOwnershipAndAbandonedMutex NotificationState AsyncSlotPoolAndTransferGate SharedSlotCompletionRules ViewportCheckSequence AsyncSendRing PROPERTIES TIMEOUT 60 RUN_SERIAL TRUE)
