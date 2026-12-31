# Performance tests

PerfTestTarget(perf_gut_filequeue_tail
    SOURCES
        perf_gut_filequeue_tail.cpp
    LIBRARIES
        gut
    DEPENDS
        googlebenchmark
)

if (NOT USE_ADDR_SANITIZER AND NOT USE_LEAK_SANITIZER AND NOT USE_THREAD_SANITIZER)
    PerfTestTarget(perf_gut_filequeue_tail_alloc
        SOURCES
            perf_gut_filequeue_tail.cpp
        COMPILE_DEFINITIONS
            PERF_GUT_ALLOC_CHECK
        LIBRARIES
            gut
        DEPENDS
            googlebenchmark
        DISABLE
    )
endif()

PerfTestTarget(perf_gut_queue
    SOURCES
        perf_gut_queue.cpp
    LIBRARIES
        gut
    DEPENDS
        googlebenchmark
)

if (NOT USE_ADDR_SANITIZER AND NOT USE_LEAK_SANITIZER AND NOT USE_THREAD_SANITIZER)
    PerfTestTarget(perf_gut_queue_alloc
        SOURCES
            perf_gut_queue.cpp
        COMPILE_DEFINITIONS
            PERF_GUT_ALLOC_CHECK
        LIBRARIES
            gut
        DEPENDS
            googlebenchmark
        DISABLE
    )
endif()

# Unit tests

TestTarget(ut_gut_circular_buffer
    SOURCES
        ut_gut_circular_buffer.cpp
    LIBRARIES
        gut
    DEPENDS
        googletest
)

TestTarget(ut_gut_cleaner
    SOURCES
        ut_gut_cleaner.cpp
    LIBRARIES
        gut
    DEPENDS
        googletest
)

TestTarget(ut_gut_directory
    SOURCES
        ut_gut_directory.cpp
    LIBRARIES
        gut
    DEPENDS
        googletest
)

TestTarget(ut_gut_filequeue
    SOURCES
        ut_gut_filequeue.cpp
    LIBRARIES
        gut
    DEPENDS
        googletest
)

TestTarget(ut_gut_flat_map
    SOURCES
        ut_gut_flat_map.cpp
    LIBRARIES
        gut
    DEPENDS
        googletest
)

TestTarget(ut_gut_fq_notifier
    SOURCES
        ut_gut_fq_notifier.cpp
    LIBRARIES
        gut
    DEPENDS
        googletest
)

TestTarget(ut_gut_fq_queue
    SOURCES
        ut_gut_fq_queue.cpp
    LIBRARIES
        gut
    DEPENDS
        googletest
)

TestTarget(ut_gut_fq_tail
    SOURCES
        ut_gut_fq_tail.cpp
    LIBRARIES
        gut
    DEPENDS
        googletest
)

TestTarget(ut_gut_generator
    SOURCES
        ut_gut_generator.cpp
    LIBRARIES
        gut
    DEPENDS
        googletest
)

TestTarget(ut_gut_intrusive_ptr
    SOURCES
        ut_gut_intrusive_ptr.cpp
    LIBRARIES
        gut
    DEPENDS
        googletest
)

TestTarget(ut_gut_memory
    SOURCES
        ut_gut_memory.cpp
    LIBRARIES
        gut
    DEPENDS
        googletest
)

TestTarget(ut_gut_stageitem
    SOURCES
        ut_gut_stageitem.cpp
    LIBRARIES
        gut
    DEPENDS
        googletest
)

TestTarget(ut_gut_stagequeue
    SOURCES
        ut_gut_stagequeue.cpp
    LIBRARIES
        gut
    DEPENDS
        googletest
)
