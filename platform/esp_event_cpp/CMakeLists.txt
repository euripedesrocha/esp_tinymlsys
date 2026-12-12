idf_component_register(
    SRCS "event.cpp"
    INCLUDE_DIRS "include"
    REQUIRES esp_platform_cpp esp_event
)

if(NOT CONFIG_COMPILER_CXX_EXCEPTIONS)
    message(FATAL_ERROR "esp_event_cpp requires CONFIG_COMPILER_CXX_EXCEPTIONS=y")
endif()
