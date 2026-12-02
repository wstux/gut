set(GUT_QUEUE_ITEM_SIZE           "" CACHE STRING "Size of internal queue item buffer in bytes")
set(GUT_QUEUE_FILEQUEUE_SIZE      "" CACHE STRING "Size of internal file queue buffer in bytes")
set(GUT_QUEUE_SINK_FILEQUEUE_SIZE "" CACHE STRING "Size of internal sink file queue buffer in bytes")
set(GUT_QUEUE_STAGEQUEUE_SIZE     "" CACHE STRING "Size of internal stage queue buffer in bytes")

if (GUT_QUEUE_ITEM_SIZE)
    set(GUT_QUEUE_ITEM_SIZE_COMPILE_DEFINITION "GUT_QUEUE_ITEM_SIZE=${GUT_QUEUE_ITEM_SIZE}")
endif()

if (GUT_QUEUE_FILEQUEUE_SIZE)
    set(GUT_QUEUE_FILEQUEUE_SIZE_COMPILE_DEFINITION "GUT_QUEUE_FILEQUEUE_SIZE=${GUT_QUEUE_FILEQUEUE_SIZE}")
endif()

if (GUT_QUEUE_SINK_FILEQUEUE_SIZE)
    set(GUT_QUEUE_SINK_FILEQUEUE_SIZE_COMPILE_DEFINITION "GUT_QUEUE_SINK_FILEQUEUE_SIZE=${GUT_QUEUE_SINK_FILEQUEUE_SIZE}")
endif()

if (GUT_QUEUE_STAGEQUEUE_SIZE)
    set(GUT_QUEUE_STAGEQUEUE_SIZE_COMPILE_DEFINITION "GUT_QUEUE_STAGEQUEUE_SIZE=${GUT_QUEUE_STAGEQUEUE_SIZE}")
endif()

LibTarget(gut STATIC
    HEADERS
        fileitem.h
        filequeue.h
        logging_handler.h
        stageitem.h
        stagequeue.h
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
        ${GUT_QUEUE_FILEQUEUE_SIZE_COMPILE_DEFINITION}
        ${GUT_QUEUE_SINK_FILEQUEUE_SIZE_COMPILE_DEFINITION}
        ${GUT_QUEUE_STAGEQUEUE_SIZE_COMPILE_DEFINITION}
)
