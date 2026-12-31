include(${CMAKE_CURRENT_LIST_DIR}/../../../../common/Common.cmake)

idf_component_register(
    SRCS
        ../../main.c
        ${CIOT_SRCS}
        ${CIOT_ESP8266_SRCS}
        ${CIOT_PB_V2_SRCS}
    INCLUDE_DIRS
        ../..
        ${CIOT_INCLUDE_DIRS}
        ${CIOT_PB_INCLUDE_DIRS}
)
