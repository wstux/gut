set(GUT_QUEUE_ITEM_SIZE "" CACHE STRING "Size of internal queue item buffer in bytes")

if (GUT_QUEUE_ITEM_SIZE)
    set(GUT_QUEUE_ITEM_SIZE_COMPILE_DEFINITION "GUT_QUEUE_ITEM_SIZE=${GUT_QUEUE_ITEM_SIZE}")
endif()

LibTarget(gut STATIC
    SOURCES
        details/directory.cpp
        details/entry.cpp
        details/fileitem.cpp
        details/filequeue.cpp
        details/stageitem.cpp
        details/stagequeue.cpp
        details/filequeue/cleaner.cpp
        details/filequeue/head.cpp
        details/filequeue/notifier.cpp
        details/filequeue/queue.cpp
        details/filequeue/tail.cpp
        details/utils/generator.cpp
        details/utils/tmp_dir.cpp
    INCLUDE_DIR
        src/libs
    COMPILE_DEFINITIONS
        ${GUT_QUEUE_ITEM_SIZE_COMPILE_DEFINITION}
)
