cmake_minimum_required(VERSION 3.10...3.25)

project(testbench)

include(../../../common/Common.cmake)

add_executable(${PROJECT_NAME}
    ../main.c
    ${CIOT_SRCS}
    ${CIOT_PB_V2_SRCS}
    ${CIOT_MG_SRCS}
    ${CIOT_WIN_SRCS}
)

target_include_directories(${PROJECT_NAME} PRIVATE
    ..
    ${CIOT_INCLUDE_DIRS}
    ${CIOT_PB_INCLUDE_DIRS}
)

if(WIN32)
    target_link_libraries(${PROJECT_NAME} iphlpapi ws2_32 bcrypt)
endif()
