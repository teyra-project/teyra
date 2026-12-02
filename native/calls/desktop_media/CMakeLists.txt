cmake_minimum_required(VERSION 3.20)
project(teyra_desktop_call_media C)

find_package(PkgConfig REQUIRED)
pkg_check_modules(GST REQUIRED IMPORTED_TARGET
    gstreamer-1.0>=1.22
    gstreamer-app-1.0
    gstreamer-sdp-1.0
    gstreamer-video-1.0
    gstreamer-webrtc-1.0
)

add_library(teyra_call_media SHARED bridge.c)
target_link_libraries(teyra_call_media PRIVATE PkgConfig::GST)
target_compile_definitions(teyra_call_media PRIVATE GST_USE_UNSTABLE_API)
target_compile_features(teyra_call_media PRIVATE c_std_11)
set_target_properties(teyra_call_media PROPERTIES C_VISIBILITY_PRESET hidden)
option(TEYRA_CALL_MEDIA_TEST "Build the two-peer native media test" OFF)
if(TEYRA_CALL_MEDIA_TEST)
    add_executable(teyra_call_media_test bridge.c loopback.c)
    target_link_libraries(teyra_call_media_test PRIVATE PkgConfig::GST)
    target_compile_features(teyra_call_media_test PRIVATE c_std_11)
    target_compile_definitions(teyra_call_media_test PRIVATE GST_USE_UNSTABLE_API TEYRA_CALL_MEDIA_TEST)
    enable_testing()
    add_test(NAME desktop_call_media_loopback COMMAND teyra_call_media_test)
endif()
install(TARGETS teyra_call_media RUNTIME DESTINATION . LIBRARY DESTINATION .)
