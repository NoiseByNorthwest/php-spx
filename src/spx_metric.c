/* SPX - A seamless profiler for PHP
 * Copyright (C) 2017-2026 Sylvain Lassaut <NoiseByNorthwest@gmail.com>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */


#include <string.h>
#include <stdlib.h>

#include "spx_metric.h"
#include "spx_resource_stats.h"
#include "spx_thread.h"
#include "spx_php.h"
#include "spx_utils.h"

#ifdef __GNUC__
#   define ARRAY_INIT_INDEX(idx) [idx] = 
#else
#   error "Please open an issue"
#endif


struct spx_metric_collector_t {
    spx_metric_t enabled_metrics[SPX_METRIC_COUNT];
    size_t enabled_metric_indexes[SPX_METRIC_COUNT];
    size_t enabled_metric_count;
    int derived_metric_enabled;
    double ref_values[SPX_METRIC_COUNT];
    double last_values[SPX_METRIC_COUNT];
    double current_fixed_noise[SPX_METRIC_COUNT];
    double suspend_values[SPX_METRIC_COUNT];
    double suspend_cpu_time;
    size_t suspend_wall_time;
    int suspended;
};


static size_t metric_handler_idle_time(void);
static size_t metric_handler_io_bytes(void);
static size_t metric_handler_io_r_bytes(void);
static size_t metric_handler_io_w_bytes(void);
static size_t metric_handler_fiber_suspend_time(void);
static size_t metric_handler_fiber_suspend_count(void);

static void memoize_io_stats(void);
static size_t memoized_metric_value(spx_metric_t metric);

static void collect_raw_values(const spx_metric_collector_t * collector, double * current_values);

const spx_metric_info_t spx_metric_info[SPX_METRIC_COUNT] = {
    ARRAY_INIT_INDEX(SPX_METRIC_WALL_TIME) {
        "wt",
        "Wall time",
        "Wall time",
        SPX_FMT_TIME,
        0,
        0,
        spx_resource_stats_wall_time,
    },
    ARRAY_INIT_INDEX(SPX_METRIC_CPU_TIME) {
        "ct",
        "CPU time",
        "CPU time",
        SPX_FMT_TIME,
        0,
        0,
        spx_resource_stats_cpu_time,
    },
    ARRAY_INIT_INDEX(SPX_METRIC_IDLE_TIME) {
        "it",
        "Idle time",
        "Idle time",
        SPX_FMT_TIME,
        0,
        1,
        metric_handler_idle_time,
    },
    ARRAY_INIT_INDEX(SPX_METRIC_ZE_MEMORY_USAGE) {
        "zm",
        "ZE memory usage",
        "Zend Engine memory usage",
        SPX_FMT_MEMORY,
        1,
        0,
        spx_php_zend_memory_usage,
    },
    ARRAY_INIT_INDEX(SPX_METRIC_ZE_MEMORY_ALLOC_COUNT) {
        "zmac",
        "ZE alloc count",
        "Zend Engine allocation count",
        SPX_FMT_QUANTITY,
        0,
        0,
        spx_php_zend_memory_alloc_count,
    },
    ARRAY_INIT_INDEX(SPX_METRIC_ZE_MEMORY_ALLOC_BYTES) {
        "zmab",
        "ZE alloc bytes",
        "Zend Engine allocated bytes",
        SPX_FMT_MEMORY,
        0,
        0,
        spx_php_zend_memory_alloc_bytes,
    },
    ARRAY_INIT_INDEX(SPX_METRIC_ZE_MEMORY_FREE_COUNT) {
        "zmfc",
        "ZE free count",
        "Zend Engine free count",
        SPX_FMT_QUANTITY,
        0,
        0,
        spx_php_zend_memory_free_count,
    },
    ARRAY_INIT_INDEX(SPX_METRIC_ZE_MEMORY_FREE_BYTES) {
        "zmfb",
        "ZE free bytes",
        "Zend Engine freed bytes",
        SPX_FMT_MEMORY,
        0,
        0,
        spx_php_zend_memory_free_bytes,
    },
    ARRAY_INIT_INDEX(SPX_METRIC_ZE_GC_RUNS) {
        "zgr",
        "ZE GC runs",
        "Zend Engine GC run count",
        SPX_FMT_QUANTITY,
        0,
        0,
        spx_php_zend_gc_run_count,
    },
    ARRAY_INIT_INDEX(SPX_METRIC_ZE_GC_ROOT_BUFFER) {
        "zgb",
        "ZE GC root buffer",
        "Zend Engine GC root buffer length",
        SPX_FMT_QUANTITY,
        1,
        0,
        spx_php_zend_gc_root_buffer_length,
    },
    ARRAY_INIT_INDEX(SPX_METRIC_ZE_GC_COLLECTED) {
        "zgc",
        "ZE GC collected",
        "Zend Engine GC collected cycle count",
        SPX_FMT_QUANTITY,
        0,
        0,
        spx_php_zend_gc_collected_count,
    },
    ARRAY_INIT_INDEX(SPX_METRIC_ZE_INCLUDED_FILE_COUNT) {
        "zif",
        "ZE file count",
        "Zend Engine included file count",
        SPX_FMT_QUANTITY,
        0,
        0,
        spx_php_zend_included_file_count,
    },
    ARRAY_INIT_INDEX(SPX_METRIC_ZE_INCLUDED_LINE_COUNT) {
        "zil",
        "ZE line count",
        "Zend Engine included line count",
        SPX_FMT_QUANTITY,
        0,
        0,
        spx_php_zend_included_line_count,
    },
    ARRAY_INIT_INDEX(SPX_METRIC_ZE_USER_CLASS_COUNT) {
        "zuc",
        "ZE class count",
        "Zend Engine user class count",
        SPX_FMT_QUANTITY,
        0,
        0,
        spx_php_zend_class_count,
    },
    ARRAY_INIT_INDEX(SPX_METRIC_ZE_USER_FUNCTION_COUNT) {
        "zuf",
        "ZE func. count",
        "Zend Engine user function count",
        SPX_FMT_QUANTITY,
        0,
        0,
        spx_php_zend_function_count,
    },
    ARRAY_INIT_INDEX(SPX_METRIC_ZE_USER_OPCODE_COUNT) {
        "zuo",
        "ZE opcodes count",
        "Zend Engine user opcode count",
        SPX_FMT_QUANTITY,
        0,
        0,
        spx_php_zend_opcode_count,
    },
    ARRAY_INIT_INDEX(SPX_METRIC_ZE_OBJECT_COUNT) {
        "zo",
        "ZE object count",
        "Zend Engine object count",
        SPX_FMT_QUANTITY,
        1,
        0,
        spx_php_zend_object_count,
    },
    ARRAY_INIT_INDEX(SPX_METRIC_ZE_ERROR_COUNT) {
        "ze",
        "ZE error count",
        "Zend Engine error count",
        SPX_FMT_QUANTITY,
        0,
        0,
        spx_php_zend_error_count,
    },
    ARRAY_INIT_INDEX(SPX_METRIC_MEM_OWN_RSS) {
        "mor",
        "Own RSS",
        "Process's own RSS",
        SPX_FMT_MEMORY,
        1,
        0,
        spx_resource_stats_own_rss,
    },
    ARRAY_INIT_INDEX(SPX_METRIC_IO_BYTES) {
        "io",
        "I/O Bytes",
        "I/O Bytes (reads + writes)",
        SPX_FMT_MEMORY,
        0,
        1,
        metric_handler_io_bytes,
    },
    ARRAY_INIT_INDEX(SPX_METRIC_IO_RBYTES) {
        "ior",
        "I/O Read Bytes",
        "I/O Read Bytes",
        SPX_FMT_MEMORY,
        0,
        1,
        metric_handler_io_r_bytes,
    },
    ARRAY_INIT_INDEX(SPX_METRIC_IO_WBYTES) {
        "iow",
        "I/O Written Bytes",
        "I/O Written Bytes",
        SPX_FMT_MEMORY,
        0,
        1,
        metric_handler_io_w_bytes,
    },
    ARRAY_INIT_INDEX(SPX_METRIC_FIBER_SUSPEND_TIME) {
        "fs",
        "Fiber suspend",
        "Fiber suspend time",
        SPX_FMT_TIME,
        0,
        0,
        metric_handler_fiber_suspend_time,
    },
    ARRAY_INIT_INDEX(SPX_METRIC_FIBER_SUSPEND_COUNT) {
        "fc",
        "Fiber switches",
        "Fiber suspend count",
        SPX_FMT_QUANTITY,
        0,
        0,
        metric_handler_fiber_suspend_count,
    },
};

static SPX_THREAD_TLS struct {
    int memoized;
    size_t value;
} memoized_metric_values[SPX_METRIC_COUNT];

static SPX_THREAD_TLS double current_values[SPX_METRIC_COUNT];

static SPX_THREAD_TLS struct {
    size_t suspend_time;
    size_t suspend_count;
} fiber_suspend_stats;

spx_metric_t spx_metric_get_by_key(const char * key)
{
    SPX_METRIC_FOREACH(i, {
        if (0 == strcmp(spx_metric_info[i].key, key)) {
            return i;
        }
    });

    return SPX_METRIC_NONE;
}

spx_metric_collector_t * spx_metric_collector_create(const spx_metric_t * enabled_metrics)
{
    spx_metric_collector_t * collector = malloc(sizeof(*collector));
    if (!collector) {
        return NULL;
    }

    SPX_METRIC_FOREACH(i, {
        collector->enabled_metrics[i] = SPX_METRIC_NONE;
        collector->enabled_metric_indexes[i] = SPX_METRIC_NONE;
    });

    collector->enabled_metric_count = SPX_METRIC_COUNT;
    collector->derived_metric_enabled = 0;
    size_t i;
    for (i = 0; i < SPX_METRIC_COUNT; i++) {
        if (enabled_metrics[i] == SPX_METRIC_NONE) {
            collector->enabled_metric_count = i;

            break;
        }

        collector->enabled_metrics[i] = enabled_metrics[i];
        collector->enabled_metric_indexes[enabled_metrics[i]] = i;

        if (
            spx_metric_info[enabled_metrics[i]].derived
        ) {
            collector->derived_metric_enabled = 1;
        }
    }

    collect_raw_values(collector, collector->last_values);

    fiber_suspend_stats.suspend_time = 0;
    fiber_suspend_stats.suspend_count = 0;

    collector->suspended = 0;
    collector->suspend_cpu_time = 0;
    collector->suspend_wall_time = 0;
    SPX_METRIC_FOREACH_L(i, collector->enabled_metric_count, {
        collector->ref_values[i] = collector->last_values[i];
        collector->current_fixed_noise[i] = 0;
        collector->suspend_values[i] = 0;
    });

    return collector;
}

void spx_metric_collector_destroy(spx_metric_collector_t * collector)
{
    free(collector);
}

const spx_metric_t * spx_metric_collector_enabled_metrics(const spx_metric_collector_t * collector)
{
    return collector->enabled_metrics;
}

size_t spx_metric_collector_enabled_metric_count(const spx_metric_collector_t * collector)
{
    return collector->enabled_metric_count;
}

size_t spx_metric_collector_enabled_metric_idx(const spx_metric_collector_t * collector, spx_metric_t metric)
{
    return collector->enabled_metric_indexes[metric];
}

void spx_metric_collector_collect(spx_metric_collector_t * collector, double * values)
{
    collect_raw_values(collector, current_values);

    const size_t wall_time_idx = collector->enabled_metric_indexes[SPX_METRIC_WALL_TIME];
    const size_t cpu_time_idx = collector->enabled_metric_indexes[SPX_METRIC_CPU_TIME];

    /*
     *  This branch is required to fix cpu / wall time inconsistency (cpu > wall time within a single thread).
     *  FIXME CPU/idle time get corrected only if wall time is enabled, is it OK ?
     */
    if (
        cpu_time_idx != SPX_METRIC_NONE &&
        wall_time_idx != SPX_METRIC_NONE
    ) {
        const double ct_surplus =
            (current_values[cpu_time_idx] - collector->last_values[cpu_time_idx] - collector->current_fixed_noise[cpu_time_idx])
            - (current_values[wall_time_idx] - collector->last_values[wall_time_idx] - collector->current_fixed_noise[wall_time_idx])
        ;

        if (ct_surplus > 0) {
            collector->ref_values[cpu_time_idx] += ct_surplus;

            const size_t idle_time_idx = collector->enabled_metric_indexes[SPX_METRIC_IDLE_TIME];
            if (idle_time_idx != SPX_METRIC_NONE) {
                collector->ref_values[idle_time_idx] -= ct_surplus;
            }
        }
    }

    SPX_METRIC_FOREACH_L(i, collector->enabled_metric_count, {
        if (! spx_metric_info[collector->enabled_metrics[i]].releasable) {
            const double diff = current_values[i] - collector->last_values[i];
            if (collector->current_fixed_noise[i] > diff) {
                collector->current_fixed_noise[i] = diff;
            }
        }

        collector->ref_values[i] += collector->current_fixed_noise[i];
        collector->current_fixed_noise[i] = 0;

        collector->last_values[i] = current_values[i];
        values[i] = collector->last_values[i] - collector->ref_values[i];
    });
}

void spx_metric_collector_noise_barrier(spx_metric_collector_t * collector)
{
    collect_raw_values(collector, current_values);

    SPX_METRIC_FOREACH_L(i, collector->enabled_metric_count, {
        collector->current_fixed_noise[i] += current_values[i] - collector->last_values[i];
    });
}

void spx_metric_collector_add_fixed_noise(spx_metric_collector_t * collector, const double * noise)
{
    SPX_METRIC_FOREACH_L(i, collector->enabled_metric_count, {
        collector->current_fixed_noise[i] += noise[i];
    });
}

void spx_metric_collector_suspend(spx_metric_collector_t * collector)
{
    if (collector->suspended) {
        return;
    }

    collect_raw_values(collector, collector->suspend_values);
    if (collector->enabled_metric_indexes[SPX_METRIC_IDLE_TIME] != SPX_METRIC_NONE) {
        collector->suspend_cpu_time = (double) memoized_metric_value(SPX_METRIC_CPU_TIME);
    }
    if (collector->enabled_metric_indexes[SPX_METRIC_FIBER_SUSPEND_TIME] != SPX_METRIC_NONE) {
        const size_t wt_idx = collector->enabled_metric_indexes[SPX_METRIC_WALL_TIME];
        collector->suspend_wall_time = wt_idx != SPX_METRIC_NONE
            ? (size_t) collector->suspend_values[wt_idx]
            : spx_resource_stats_wall_time();
    }
    collector->suspended = 1;
}

void spx_metric_collector_resume(spx_metric_collector_t * collector)
{
    if (!collector->suspended) {
        return;
    }

    collector->suspended = 0;
    collect_raw_values(collector, current_values);

    if (collector->enabled_metric_indexes[SPX_METRIC_FIBER_SUSPEND_TIME] != SPX_METRIC_NONE) {
        const size_t wt_idx = collector->enabled_metric_indexes[SPX_METRIC_WALL_TIME];
        const size_t now_wt = wt_idx != SPX_METRIC_NONE
            ? (size_t) current_values[wt_idx]
            : spx_resource_stats_wall_time();
        if (now_wt > collector->suspend_wall_time) {
            fiber_suspend_stats.suspend_time += now_wt - collector->suspend_wall_time;
        }
    }
    if (collector->enabled_metric_indexes[SPX_METRIC_FIBER_SUSPEND_COUNT] != SPX_METRIC_NONE) {
        fiber_suspend_stats.suspend_count++;
    }

    SPX_METRIC_FOREACH_L(i, collector->enabled_metric_count, {
        const spx_metric_t metric = collector->enabled_metrics[i];
        if (
            metric == SPX_METRIC_WALL_TIME
            || metric == SPX_METRIC_IDLE_TIME
            || metric == SPX_METRIC_FIBER_SUSPEND_TIME
            || metric == SPX_METRIC_FIBER_SUSPEND_COUNT
        ) {
            continue;
        }

        const double delta = current_values[i] - collector->suspend_values[i];
        collector->current_fixed_noise[i] += delta;
    });

    const size_t idle_time_idx = collector->enabled_metric_indexes[SPX_METRIC_IDLE_TIME];
    if (idle_time_idx != SPX_METRIC_NONE) {
        const double cpu_delta =
            (double) memoized_metric_value(SPX_METRIC_CPU_TIME) - collector->suspend_cpu_time;
        collector->current_fixed_noise[idle_time_idx] -= cpu_delta;
    }
}

static size_t metric_handler_idle_time(void)
{
    return memoized_metric_value(SPX_METRIC_WALL_TIME) - memoized_metric_value(SPX_METRIC_CPU_TIME);
}

static size_t metric_handler_io_bytes(void)
{
    return memoized_metric_value(SPX_METRIC_IO_RBYTES) + memoized_metric_value(SPX_METRIC_IO_WBYTES);
}

static size_t metric_handler_io_w_bytes(void)
{
    memoize_io_stats();

    return memoized_metric_value(SPX_METRIC_IO_WBYTES);
}

static size_t metric_handler_io_r_bytes(void)
{
    memoize_io_stats();

    return memoized_metric_value(SPX_METRIC_IO_RBYTES);
}

static size_t metric_handler_fiber_suspend_time(void)
{
    return fiber_suspend_stats.suspend_time;
}

static size_t metric_handler_fiber_suspend_count(void)
{
    return fiber_suspend_stats.suspend_count;
}

static void memoize_io_stats(void)
{
    if (
        memoized_metric_values[SPX_METRIC_IO_RBYTES].memoized
        && memoized_metric_values[SPX_METRIC_IO_WBYTES].memoized
    ) {
        return;
    }

    size_t in, out;
    spx_resource_stats_io(&in, &out);

    memoized_metric_values[SPX_METRIC_IO_RBYTES].value = in;
    memoized_metric_values[SPX_METRIC_IO_RBYTES].memoized = 1;

    memoized_metric_values[SPX_METRIC_IO_WBYTES].value = out;
    memoized_metric_values[SPX_METRIC_IO_WBYTES].memoized = 1;
}

static size_t memoized_metric_value(spx_metric_t metric)
{
    if (! memoized_metric_values[metric].memoized) {
        memoized_metric_values[metric].value = spx_metric_info[metric].handler();
        memoized_metric_values[metric].memoized = 1;
    }

    return memoized_metric_values[metric].value;
}

static void collect_raw_values(const spx_metric_collector_t * collector, double * current_values)
{
    if (collector->derived_metric_enabled) {
        SPX_METRIC_FOREACH(i, {
            /*
                All slots must be zeroed, even for disabled metrics since an enabled derived metric can depend
                on a disabled one (e.g. idle time depends on wt & ct).
            */
            memoized_metric_values[i].memoized = 0;
        });
    } else {
        SPX_METRIC_FOREACH_L(i, collector->enabled_metric_count, {
            memoized_metric_values[collector->enabled_metrics[i]].memoized = 0;
        });
    }

    SPX_METRIC_FOREACH_L(i, collector->enabled_metric_count, {
        current_values[i] = memoized_metric_value(collector->enabled_metrics[i]);
    });
}
