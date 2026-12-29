# BearPi-Pico H3863 SDK 目录：application/samples/custom
set(src "${CMAKE_CURRENT_SOURCE_DIR}/src")
set(PUBLIC_HEADER ${PUBLIC_HEADER}
    "${src}/proto"
    "${src}/board"
    "${src}/ble"
    "${src}/app"
    PARENT_SCOPE
)
set(SOURCES ${SOURCES}
    "${src}/main.c"
    "${src}/proto/proto.c"
    "${src}/board/board_io.c"
    "${src}/ble/ble_adv.c"
    "${src}/ble/ble_service.c"
    "${src}/app/app_state.c"
    "${src}/app/proto_task.c"
    "${src}/app/sensor_tasks.c"
    "${src}/app/ble_tx_task.c"
    PARENT_SCOPE
)
