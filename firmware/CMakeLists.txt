# BearPi-Pico H3863 SDK 目录：application/samples/custom
set(src "${CMAKE_CURRENT_SOURCE_DIR}/src")
set(PUBLIC_HEADER ${PUBLIC_HEADER}
    "${src}/proto"
    "${src}/board"
    "${src}/ble"
    PARENT_SCOPE
)
set(SOURCES ${SOURCES}
    "${src}/main.c"
    "${src}/proto/proto.c"
    "${src}/board/board_io.c"
    "${src}/ble/ble_adv.c"
    "${src}/ble/ble_service.c"
    PARENT_SCOPE
)
