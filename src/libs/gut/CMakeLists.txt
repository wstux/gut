set(GUT_QUEUE_FILEITEM_SIZE       "" CACHE STRING "Size of internal file queue item buffer in bytes")
set(GUT_QUEUE_FILEQUEUE_SIZE      "" CACHE STRING "Size of internal file queue buffer in bytes")
set(GUT_QUEUE_SINK_FILEQUEUE_SIZE "" CACHE STRING "Size of internal sink file queue buffer in bytes")
set(GUT_QUEUE_STAGEITEM_SIZE      "" CACHE STRING "Size of internal stage queue item buffer in bytes")
set(GUT_QUEUE_STAGEQUEUE_SIZE     "" CACHE STRING "Size of internal stage queue buffer in bytes")

if (GUT_QUEUE_FILEITEM_SIZE)
    set(GUT_QUEUE_FILEITEM_SIZE_COMPILE_DEFINITION "GUT_QUEUE_FILEITEM_SIZE=${GUT_QUEUE_FILEITEM_SIZE}")
endif()

if (GUT_QUEUE_FILEQUEUE_SIZE)
    set(GUT_QUEUE_FILEQUEUE_SIZE_COMPILE_DEFINITION "GUT_QUEUE_FILEQUEUE_SIZE=${GUT_QUEUE_FILEQUEUE_SIZE}")
endif()

if (GUT_QUEUE_SINK_FILEQUEUE_SIZE)
    set(GUT_QUEUE_SINK_FILEQUEUE_SIZE_COMPILE_DEFINITION "GUT_QUEUE_SINK_FILEQUEUE_SIZE=${GUT_QUEUE_SINK_FILEQUEUE_SIZE}")
endif()

if (GUT_QUEUE_STAGEITEM_SIZE)
    set(GUT_QUEUE_STAGEITEM_SIZE_COMPILE_DEFINITION "GUT_QUEUE_STAGEITEM_SIZE=${GUT_QUEUE_STAGEITEM_SIZE}")
endif()

if (GUT_QUEUE_STAGEQUEUE_SIZE)
    set(GUT_QUEUE_STAGEQUEUE_SIZE_COMPILE_DEFINITION "GUT_QUEUE_STAGEQUEUE_SIZE=${GUT_QUEUE_STAGEQUEUE_SIZE}")
endif()

LibTarget(gut STATIC
    HEADERS
        export.h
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
        ${GUT_QUEUE_FILEITEM_SIZE_COMPILE_DEFINITION}
        ${GUT_QUEUE_FILEQUEUE_SIZE_COMPILE_DEFINITION}
        ${GUT_QUEUE_SINK_FILEQUEUE_SIZE_COMPILE_DEFINITION}
        ${GUT_QUEUE_STAGEITEM_SIZE_COMPILE_DEFINITION}
        ${GUT_QUEUE_STAGEQUEUE_SIZE_COMPILE_DEFINITION}
    GENERATE_EXPORT
)
