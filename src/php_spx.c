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


#include <stdio.h>

#if ! defined(ZTS) && ! defined(_WIN32)
#   define USE_SIGNAL
#endif

#ifdef USE_SIGNAL
#   include <signal.h>
#endif

#include "php_spx.h"
#include "ext/standard/info.h"

#include "spx_thread.h"
#include "spx_config.h"
#include "spx_php.h"
#include "spx_utils.h"
#include "spx_metric.h"
#include "spx_resource_stats.h"
#include "spx_profiler_tracer.h"
#include "spx_profiler_sampler.h"
#include "spx_reporter_fp.h"
#include "spx_reporter_full.h"
#include "spx_reporter_trace.h"

typedef struct {
    void (*init) (void);
    void (*shutdown) (void);
} execution_handler_t;

static SPX_THREAD_TLS struct {
    int cli_sapi;
    spx_config_t config;

    execution_handler_t * execution_handler;

    struct {
#ifdef USE_SIGNAL
        struct {
            int handler_set;
            struct {
                struct sigaction sigint;
                struct sigaction sigterm;
            } prev_handler;

            volatile sig_atomic_t handler_called;
            volatile sig_atomic_t probing;
            volatile sig_atomic_t stop;
            int signo;
        } sig_handling;
#endif

        char full_report_key[512];
        spx_metric_collector_t * metric_collector;
        spx_profiler_reporter_t * reporter;
        spx_profiler_t * profiler;
        const void * fiber_ctx;
        int paused;
        size_t span_depth;
    } profiling_handler;
} context;

ZEND_BEGIN_MODULE_GLOBALS(spx)
    zend_bool debug;
    zend_bool use_observer_api;
    const char * data_dir;
    zend_bool http_enabled;
    const char * http_key;
    const char * http_ip_var;
    const char * http_trusted_proxies;
    const char * http_ip_whitelist;
    const char * http_ui_assets_dir;
    const char * http_profiling_enabled;
    const char * http_profiling_auto_start;
    const char * http_profiling_builtins;
    const char * http_profiling_sampling_period;
    const char * http_profiling_depth;
    const char * http_profiling_metrics;
ZEND_END_MODULE_GLOBALS(spx)

ZEND_DECLARE_MODULE_GLOBALS(spx)

#ifdef ZTS
#   define SPX_G(v) TSRMG(spx_globals_id, zend_spx_globals *, v)
#else
#   define SPX_G(v) (spx_globals.v)
#endif

PHP_INI_BEGIN()
    STD_PHP_INI_ENTRY(
        "spx.debug", "0", PHP_INI_SYSTEM,
        OnUpdateBool, debug, zend_spx_globals, spx_globals
    )
    STD_PHP_INI_ENTRY(
        "spx.use_observer_api", "1", PHP_INI_SYSTEM,
        OnUpdateBool, use_observer_api, zend_spx_globals, spx_globals
    )
    STD_PHP_INI_ENTRY(
        "spx.data_dir", "/tmp/spx", PHP_INI_SYSTEM,
        OnUpdateString, data_dir, zend_spx_globals, spx_globals
    )
    STD_PHP_INI_ENTRY(
        "spx.http_enabled", "0", PHP_INI_SYSTEM,
        OnUpdateBool, http_enabled, zend_spx_globals, spx_globals
    )
    STD_PHP_INI_ENTRY(
        "spx.http_key", "", PHP_INI_SYSTEM,
        OnUpdateString, http_key, zend_spx_globals, spx_globals
    )
    STD_PHP_INI_ENTRY(
        "spx.http_ip_var", "REMOTE_ADDR", PHP_INI_SYSTEM,
        OnUpdateString, http_ip_var, zend_spx_globals, spx_globals
    )
    STD_PHP_INI_ENTRY(
        "spx.http_trusted_proxies", "127.0.0.1", PHP_INI_SYSTEM,
        OnUpdateString, http_trusted_proxies, zend_spx_globals, spx_globals
    )
    STD_PHP_INI_ENTRY(
        "spx.http_ip_whitelist", "", PHP_INI_SYSTEM,
        OnUpdateString, http_ip_whitelist, zend_spx_globals, spx_globals
    )
    STD_PHP_INI_ENTRY(
        "spx.http_ui_assets_dir", SPX_HTTP_UI_ASSETS_DIR, PHP_INI_SYSTEM,
        OnUpdateString, http_ui_assets_dir, zend_spx_globals, spx_globals
    )
    STD_PHP_INI_ENTRY(
        "spx.http_profiling_enabled", NULL, PHP_INI_SYSTEM,
        OnUpdateString, http_profiling_enabled, zend_spx_globals, spx_globals
    )
    STD_PHP_INI_ENTRY(
        "spx.http_profiling_auto_start", NULL, PHP_INI_SYSTEM,
        OnUpdateString, http_profiling_auto_start, zend_spx_globals, spx_globals
    )
    STD_PHP_INI_ENTRY(
        "spx.http_profiling_builtins", NULL, PHP_INI_SYSTEM,
        OnUpdateString, http_profiling_builtins, zend_spx_globals, spx_globals
    )
    STD_PHP_INI_ENTRY(
        "spx.http_profiling_sampling_period", NULL, PHP_INI_SYSTEM,
        OnUpdateString, http_profiling_sampling_period, zend_spx_globals, spx_globals
    )
    STD_PHP_INI_ENTRY(
        "spx.http_profiling_depth", NULL, PHP_INI_SYSTEM,
        OnUpdateString, http_profiling_depth, zend_spx_globals, spx_globals
    )
    STD_PHP_INI_ENTRY(
        "spx.http_profiling_metrics", NULL, PHP_INI_SYSTEM,
        OnUpdateString, http_profiling_metrics, zend_spx_globals, spx_globals
    )
PHP_INI_END()

static PHP_MINIT_FUNCTION(spx);
static PHP_MSHUTDOWN_FUNCTION(spx);
static PHP_RINIT_FUNCTION(spx);
static PHP_RSHUTDOWN_FUNCTION(spx);
static PHP_MINFO_FUNCTION(spx);
static PHP_FUNCTION(spx_profiler_start);
static PHP_FUNCTION(spx_profiler_stop);
static PHP_FUNCTION(spx_profiler_full_report_set_custom_metadata_str);
static PHP_FUNCTION(spx_ui_handle_request);

static int check_access(const char * request_key);

static void profiling_handler_init(void);
static void profiling_handler_shutdown(void);
static void profiling_handler_start(void);
static void profiling_handler_stop(void);
static void profiling_handler_ex_set_context(void);
static void profiling_handler_ex_unset_context(void);
static void profiling_handler_ex_hook_before(void);
static void profiling_handler_ex_hook_after(void);
static void profiling_handler_fiber_switch(const void * from, const void * to);
static void profiling_handler_fiber_destroy(const void * destroying);
#ifdef USE_SIGNAL
static void profiling_handler_sig_terminate(void);
static void profiling_handler_sig_handler(int signo);
static void profiling_handler_sig_set_handler(void);
static void profiling_handler_sig_unset_handler(void);
#endif

static void http_ui_handler_init(void);
static void http_ui_handler_shutdown(void);
static int  http_ui_handle_data_request(const char * data_dir, const char *relative_path);
static void http_ui_handle_request(const char * ui_uri);
static int  http_ui_handle_static_file(const char * file_name);
static void http_ui_list_metadata_files_callback(const char * file_name, size_t count);
static void http_ui_read_stream_content(FILE * stream, size_t (*callback) (const void * ptr, size_t len));

static execution_handler_t profiling_handler = {
    profiling_handler_init,
    profiling_handler_shutdown
};

static execution_handler_t http_ui_handler = {
    http_ui_handler_init,
    http_ui_handler_shutdown
};

ZEND_BEGIN_ARG_INFO_EX(arginfo_spx_profiler_start, 0, 0, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(arginfo_spx_profiler_stop, 0, 0, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(arginfo_spx_profiler_full_report_set_custom_metadata_str, 0, 0, 1)
    ZEND_ARG_TYPE_INFO(0, customMetadataStr, IS_STRING, 0)
ZEND_END_ARG_INFO()

ZEND_BEGIN_ARG_INFO_EX(arginfo_spx_ui_handle_request, 0, 0, 0)
ZEND_END_ARG_INFO()

static zend_function_entry spx_functions[] = {
    PHP_FE(spx_profiler_start, arginfo_spx_profiler_start)
    PHP_FE(spx_profiler_stop, arginfo_spx_profiler_stop)
    PHP_FE(spx_profiler_full_report_set_custom_metadata_str, arginfo_spx_profiler_full_report_set_custom_metadata_str)
    PHP_FE(spx_ui_handle_request, arginfo_spx_ui_handle_request)
    PHP_FE_END
};

zend_module_entry spx_module_entry = {
    STANDARD_MODULE_HEADER,
    PHP_SPX_EXTNAME,
    spx_functions,
    PHP_MINIT(spx),
    PHP_MSHUTDOWN(spx),
    PHP_RINIT(spx),
    PHP_RSHUTDOWN(spx),
    PHP_MINFO(spx),
    PHP_SPX_VERSION,
    PHP_MODULE_GLOBALS(spx),
    NULL,
    NULL,
    NULL,
    STANDARD_MODULE_PROPERTIES_EX
};

#ifdef COMPILE_DL_SPX
ZEND_GET_MODULE(spx)
#endif

static PHP_MINIT_FUNCTION(spx)
{
    REGISTER_INI_ENTRIES();

    if (spx_php_is_cli_sapi()) {
        /*
            In CLI, the configuration only comes from the environment. It is
            already set at this point and cannot change for the single request
            of the process. When profiling is not enabled, nothing has to be
            hooked, and an observer slows down every function call even when it
            does nothing.
        */
        spx_config_t config;
        spx_config_get(&config, 1, SPX_CONFIG_SOURCE_ENV, -1);
        if (!config.enabled) {
            return SUCCESS;
        }
    }

    spx_php_global_hooks_init(SPX_G(use_observer_api));

#ifdef ZTS
    /*
        Global hooks cannot be set per request under ZTS, since the hooked
        pointers are shared by all threads, so they are set once here for the
        whole process. They are kept inert until a request actually enables
        them, see spx_php_global_hooks_disable().

        Overriding the zend_execute_ex hook disables the PHP JIT. For this
        reason, spx_php_global_hooks_set() overrides it only when the
        alternative instrumentation infrastructure (Zend Observer API) is not
        used, either because it has been explicitly disabled or because it is
        not available on the current PHP version.

        The zend_execute_ex hook has a second role: it is also what stops the
        requested script from running, so that the web UI can take its place.
        This is why http_ui_handler_init() forces it on NTS. Under ZTS it cannot
        be set per request, so with the Zend Observer API SPX can no longer serve
        its web UI in place of the requested script, for web server SAPIs such as
        FPM, mod_php or CGI.

        However, this limitation is relatively minor, since PHP is typically not
        built with ZTS in those contexts (except on Windows).

        We can therefore assume that PHP will be ZTS-enabled in new generation
        runtime environments (e.g. FrankenPHP), where the web UI can be served
        via spx_ui_handle_request() instead.
    */
    spx_php_global_hooks_set(SPX_G(use_observer_api));
#endif

    return SUCCESS;
}

static PHP_MSHUTDOWN_FUNCTION(spx)
{
#ifdef ZTS
    spx_php_global_hooks_unset();
#endif

    UNREGISTER_INI_ENTRIES();

    return SUCCESS;
}

static PHP_RINIT_FUNCTION(spx)
{
#ifdef ZTS
    spx_php_global_hooks_disable();
#endif

    context.execution_handler = NULL;
    context.cli_sapi = spx_php_is_cli_sapi();

    if (context.cli_sapi) {
        spx_config_get(&context.config, context.cli_sapi, SPX_CONFIG_SOURCE_ENV, -1);
    } else {
        spx_config_get(
            &context.config,
            context.cli_sapi,
            SPX_CONFIG_SOURCE_HTTP_COOKIE,
            SPX_CONFIG_SOURCE_HTTP_HEADER,
            SPX_CONFIG_SOURCE_HTTP_QUERY_STRING,
            -1
        );

        /*
            The access (multi-factor authentication check) is required as long as the client request the
            access to the web UI or to profile the current script.
        */
        const int access_required = context.config.ui_uri || context.config.enabled;

        if (!access_required || !check_access(context.config.key)) {
            /*
                If the access is not required or not granted, we have to read the config again, from the INI source only.
            */
            spx_config_get(
                &context.config,
                context.cli_sapi,
                SPX_CONFIG_SOURCE_INI,
                -1
            );
        }
    }

    if (context.config.ui_uri) {
        context.execution_handler = &http_ui_handler;
    } else {
        if (context.config.enabled) {
            context.execution_handler = &profiling_handler;
        }

        if (!context.cli_sapi && SPX_G(debug)) {
            spx_php_output_add_header_linef(
                "SPX-Debug-Profiling-Triggered: %d",
                context.config.enabled
            );
        }
    }

    if (!context.execution_handler) {
        return SUCCESS;
    }

    context.execution_handler->init();

    return SUCCESS;
}

static PHP_RSHUTDOWN_FUNCTION(spx)
{
    if (context.execution_handler) {
        context.execution_handler->shutdown();
    }

#ifdef ZTS
    spx_php_global_hooks_disable();
#endif

    return SUCCESS;
}

static PHP_MINFO_FUNCTION(spx)
{
    php_info_print_table_start();

    php_info_print_table_row(2, PHP_SPX_EXTNAME " Support", "enabled");
    php_info_print_table_row(2, PHP_SPX_EXTNAME " Version", PHP_SPX_VERSION);
    php_info_print_table_row(
        2, PHP_SPX_EXTNAME " Zstandard available",
#ifdef HAVE_ZSTD
        "yes"
#else
        "no"
#endif
    );

    php_info_print_table_end();

    DISPLAY_INI_ENTRIES();
}

static PHP_FUNCTION(spx_profiler_start)
{
    if (context.execution_handler != &profiling_handler) {
        spx_php_log_notice("spx_profiler_start(): profiling is not enabled");

        return;
    }

    if (context.config.auto_start) {
        spx_php_log_notice("spx_profiler_start(): automatic start is not disabled");

        return;
    }

    if (
        context.profiling_handler.profiler
        && context.profiling_handler.fiber_ctx != spx_php_current_fiber_context()
    ) {
        /*
            Another fiber/coroutine currently owns the active profiling span.
        */
        return;
    }

    context.profiling_handler.span_depth++;
    if (context.profiling_handler.span_depth > 1) {
        /*
            Starting a nested span, nothing to do.
        */
        return;
    }

    if (context.profiling_handler.profiler) {
        return;
    }

    profiling_handler_start();

    if (!context.profiling_handler.profiler) {
        context.profiling_handler.span_depth = 0;
        spx_php_log_notice("spx_profiler_start(): failure, nothing will be profiled");

        return;
    }

    const size_t depth = spx_php_current_traced_depth();
    if (depth == 0) {
        return;
    }

    spx_php_function_t * current_stack = malloc(depth * sizeof(*current_stack));
    if (!current_stack) {
        spx_php_log_notice("spx_profiler_start(): allocation failure");

        return;
    }

    int i = (int) depth - 1;

    spx_php_current_function(&current_stack[i]);

    if (! context.config.builtins && spx_php_is_internal_function(&current_stack[i])) {
        if (! spx_php_previous_userland_function(&current_stack[i], &current_stack[i])) {
            spx_php_log_notice("spx_profiler_start(): corrupted stack tracking: missing frame");

            goto end;
        }
    }

    for (;;) {
        i--;

        if (i < 0) {
            break;
        }

        if (! spx_php_previous_userland_function(&current_stack[i + 1], &current_stack[i])) {
            spx_php_log_notice("spx_profiler_start(): corrupted stack tracking: missing frame");

            goto end;
        }
    }

    if (current_stack[0].depth > 1) {
        spx_php_log_notice("spx_profiler_start(): corrupted stack tracking: unexpected frame");

        goto end;
    }

    for (i = 0; i < (int) depth; i++) {
        context.profiling_handler.profiler->call_start(
            context.profiling_handler.profiler,
            &current_stack[i]
        );
    }

end:
    free(current_stack);
}

static PHP_FUNCTION(spx_profiler_stop)
{
    if (context.execution_handler != &profiling_handler) {
        spx_php_log_notice("spx_profiler_stop(): profiling is not enabled");

        return;
    }

    if (context.config.auto_start) {
        spx_php_log_notice("spx_profiler_stop(): automatic start is not disabled");

        return;
    }

    if (
        context.profiling_handler.profiler
        && context.profiling_handler.fiber_ctx != spx_php_current_fiber_context()
    ) {
        /*
            Another fiber/coroutine owns the active profiling span.
        */
        return;
    }

    if (context.profiling_handler.span_depth == 0) {
        /*
            No active span, nothing to do.
        */
        return;
    }

    context.profiling_handler.span_depth--;

    if (context.profiling_handler.span_depth > 0) {
        /*
            Leaving a nested span, nothing to do.
        */
        return;
    }

    profiling_handler_stop();

    if (context.profiling_handler.full_report_key[0]) {
        RETURN_STRING(context.profiling_handler.full_report_key);
    }
}

static PHP_FUNCTION(spx_profiler_full_report_set_custom_metadata_str)
{
    char * custom_metadata_str;
    size_t custom_metadata_str_len;

#if ZEND_MODULE_API_NO >= 20170718
    ZEND_PARSE_PARAMETERS_START(1, 1)
        Z_PARAM_STRING(custom_metadata_str, custom_metadata_str_len)
    ZEND_PARSE_PARAMETERS_END();
#else
    if (
        zend_parse_parameters(
            ZEND_NUM_ARGS(),
            "s",
            &custom_metadata_str,
            &custom_metadata_str_len
        ) == FAILURE
    ) {
        return;
    }
#endif

    if (context.config.report != SPX_CONFIG_REPORT_FULL) {
        spx_php_log_notice(
            "spx_profiler_full_report_set_custom_metadata_str(): `full` report required"
        );

        return;
    }

    if (!context.profiling_handler.reporter) {
        spx_php_log_notice(
            "spx_profiler_full_report_set_custom_metadata_str(): profiling is not started"
        );

        return;
    }

    if (context.profiling_handler.fiber_ctx != spx_php_current_fiber_context()) {
        return;
    }

    if (custom_metadata_str_len > 4 * 1024) {
        spx_php_log_notice(
            "spx_profiler_full_report_set_custom_metadata_str(): too large $customMetadataStr string, it must not exceed 4KB"
        );

        return;
    }

    spx_reporter_full_set_custom_metadata_str(
        context.profiling_handler.reporter,
        custom_metadata_str
    );
}

static PHP_FUNCTION(spx_ui_handle_request)
{
    spx_config_t config;

    spx_config_get(
        &config,
        0,
        SPX_CONFIG_SOURCE_HTTP_COOKIE,
        SPX_CONFIG_SOURCE_HTTP_HEADER,
        SPX_CONFIG_SOURCE_HTTP_QUERY_STRING,
        -1
    );

    if (! config.ui_uri || ! check_access(config.key)) {
        RETURN_BOOL(0);
    }

    http_ui_handle_request(config.ui_uri);

    RETURN_BOOL(1);
}

static int check_access(const char * request_key)
{
    if (!SPX_G(http_enabled)) {
        /* HTTP profiling explicitly turned off -> not granted */

        return 0;
    }

    if (!SPX_G(http_ip_var) || SPX_G(http_ip_var)[0] == 0) {
        /* empty client ip server var name -> not granted */
        spx_php_log_notice("access not granted: http_ip_var is empty");

        return 0;
    }

    if (0 != strcmp(SPX_G(http_ip_var), "REMOTE_ADDR")) {
        if (!SPX_G(http_trusted_proxies) || SPX_G(http_trusted_proxies)[0] == 0) {
            /* empty client ip server var name -> not granted */
            spx_php_log_notice("access not granted: http_trusted_proxies is empty");

            return 0;
        }

        const char * proxy_ip_str = spx_php_global_array_get("_SERVER", "REMOTE_ADDR");
        int found = 0;

        SPX_UTILS_TOKENIZE_STRING(SPX_G(http_trusted_proxies), ',', trusted_proxy_ip_str, 64, {
            if (spx_utils_ip_match(proxy_ip_str, trusted_proxy_ip_str)) {
                found = 1;
            }
        });

        if (!found) {
            /* empty client ip server var name -> not granted */
            spx_php_log_notice("access not granted: '%s' is not a trusted proxy", proxy_ip_str);

            return 0;
        }
    }

    const char * ip_str = spx_php_global_array_get("_SERVER", SPX_G(http_ip_var));
    if (!ip_str || ip_str[0] == 0) {
        /* empty client ip -> not granted */
        spx_php_log_notice(
            "access not granted: $_SERVER[\"%s\"] is empty",
            SPX_G(http_ip_var)
        );

        return 0;
    }

    const char * authorized_ips_str = SPX_G(http_ip_whitelist);

    if (!authorized_ips_str || authorized_ips_str[0] == 0) {
        /* empty ip white list -> not granted */
        spx_php_log_notice("access not granted: IP white list is empty");

        return 0;
    }

    int ip_authorized = 0;
    SPX_UTILS_TOKENIZE_STRING(authorized_ips_str, ',', authorized_ip_str, 64, {
        if (spx_utils_ip_match(ip_str, authorized_ip_str)) {
            ip_authorized = 1;
        }
    });

    if (! ip_authorized) {
        /* ip not in whitelist -> not granted */
        spx_php_log_notice(
            "access not granted: \"%s\" IP is not in white list",
            ip_str
        );

        return 0;
    }

    if (!SPX_G(http_key) || SPX_G(http_key)[0] == 0) {
        /* empty spx.http_key (server config) -> not granted */
        spx_php_log_notice("access not granted: http_key is empty");

        return 0;
    }

    if (!request_key || request_key[0] == 0) {
        /* empty SPX_KEY (client config) -> not granted */
        spx_php_log_notice("access not granted: client key is empty");

        return 0;
    }

    if (0 != strcmp(SPX_G(http_key), request_key)) {
        /* server / client key mismatch -> not granted */
        spx_php_log_notice(
            "access not granted: server & client (\"%s\") key mismatch",
            request_key
        );

        return 0;
    }

    /* whitelisted ip and valid key -> granted */
    return 1;
}

static void profiling_handler_init(void)
{
#ifdef USE_SIGNAL
    context.profiling_handler.sig_handling.handler_set = 0;
    context.profiling_handler.sig_handling.probing = 0;
    context.profiling_handler.sig_handling.stop = 0;
    context.profiling_handler.sig_handling.handler_called = 0;
    context.profiling_handler.sig_handling.signo = -1;
#endif

    profiling_handler_ex_set_context();

    context.profiling_handler.full_report_key[0] = 0;
    context.profiling_handler.metric_collector = NULL;
    context.profiling_handler.reporter = NULL;
    context.profiling_handler.profiler = NULL;
    context.profiling_handler.fiber_ctx = NULL;
    context.profiling_handler.paused = 0;
    context.profiling_handler.span_depth = 0;

    if (context.config.auto_start) {
        profiling_handler_start();
    }
}

static void profiling_handler_shutdown(void)
{
    profiling_handler_stop();
    profiling_handler_ex_unset_context();
}

static void profiling_handler_start(void)
{
    if (context.profiling_handler.profiler) {
        return;
    }

    context.profiling_handler.metric_collector = spx_metric_collector_create(context.config.enabled_metrics);
    if (!context.profiling_handler.metric_collector) {
        goto error;
    }

    context.profiling_handler.full_report_key[0] = 0;

    switch (context.config.report) {
        default:
        case SPX_CONFIG_REPORT_FULL:
            context.profiling_handler.reporter = spx_reporter_full_create(
                SPX_G(data_dir),
                context.config.sampling_period
            );
            if (context.profiling_handler.reporter) {
                snprintf(
                    context.profiling_handler.full_report_key,
                    sizeof(context.profiling_handler.full_report_key),
                    "%s",
                    spx_reporter_full_get_key(context.profiling_handler.reporter)
                );
            }

            break;

        case SPX_CONFIG_REPORT_FLAT_PROFILE:
            context.profiling_handler.reporter = spx_reporter_fp_create(
                spx_metric_collector_enabled_metric_idx(
                    context.profiling_handler.metric_collector,
                    context.config.fp_focus
                ),
                context.config.fp_inc,
                context.config.fp_rel,
                context.config.fp_limit,
                context.config.fp_live,
                context.config.fp_color
            );

            break;

        case SPX_CONFIG_REPORT_TRACE:
            context.profiling_handler.reporter = spx_reporter_trace_create(
                context.config.trace_file,
                context.config.trace_safe
            );

            break;
    }

    if (!context.profiling_handler.reporter) {
        goto error;
    }

    context.profiling_handler.profiler = spx_profiler_tracer_create(
        context.config.max_depth,
        context.profiling_handler.metric_collector,
        context.profiling_handler.reporter
    );

    if (!context.profiling_handler.profiler) {
        goto error;
    }

    if (context.config.sampling_period > 0) {
        spx_profiler_t * sampling_profiler = spx_profiler_sampler_create(
            context.profiling_handler.profiler,
            context.config.sampling_period
        );

        if (!sampling_profiler) {
            goto error;
        }

        context.profiling_handler.profiler = sampling_profiler;
    }

    context.profiling_handler.fiber_ctx = spx_php_current_fiber_context();
    context.profiling_handler.paused = 0;

    return;

error:
    profiling_handler_stop();
}

static void profiling_handler_stop(void)
{
    spx_php_execution_finalize();

    if (context.profiling_handler.paused && context.profiling_handler.metric_collector) {
        spx_metric_collector_resume(context.profiling_handler.metric_collector);
        context.profiling_handler.paused = 0;
    }

    if (context.profiling_handler.profiler) {
        context.profiling_handler.profiler->finalize(context.profiling_handler.profiler);
        context.profiling_handler.profiler->destroy(context.profiling_handler.profiler);
        context.profiling_handler.profiler = NULL;
    }

    if (context.profiling_handler.reporter) {
        spx_profiler_reporter_destroy(context.profiling_handler.reporter);
        context.profiling_handler.reporter = NULL;
    }

    if (context.profiling_handler.metric_collector) {
        spx_metric_collector_destroy(context.profiling_handler.metric_collector);
        context.profiling_handler.metric_collector = NULL;
    }

    context.profiling_handler.fiber_ctx = NULL;
    context.profiling_handler.paused = 0;
}

static void profiling_handler_ex_set_context(void)
{
#ifndef ZTS
    spx_php_global_hooks_set(SPX_G(use_observer_api));
#endif

    spx_php_execution_init(SPX_G(use_observer_api));

    spx_php_execution_hook(
        profiling_handler_ex_hook_before,
        profiling_handler_ex_hook_after,
        context.config.builtins
    );

    spx_php_execution_fiber_hook(
        profiling_handler_fiber_switch,
        profiling_handler_fiber_destroy
    );

    spx_resource_stats_init();

#ifdef USE_SIGNAL
    if (context.cli_sapi && context.config.auto_start) {
        profiling_handler_sig_set_handler();
    }
#endif
}

static void profiling_handler_ex_unset_context(void)
{
#ifdef USE_SIGNAL
    if (context.cli_sapi && context.config.auto_start) {
        profiling_handler_sig_unset_handler();
    }
#endif

    spx_resource_stats_shutdown();
    spx_php_execution_shutdown();

#ifndef ZTS
    spx_php_global_hooks_unset();
#endif
}

static void profiling_handler_ex_hook_before(void)
{
    if (!context.profiling_handler.profiler || context.profiling_handler.paused) {
        return;
    }

#ifdef USE_SIGNAL
    context.profiling_handler.sig_handling.probing = 1;
#endif

    context.profiling_handler.profiler->call_start(context.profiling_handler.profiler, NULL);

#ifdef USE_SIGNAL
    context.profiling_handler.sig_handling.probing = 0;
    if (context.profiling_handler.sig_handling.stop) {
        profiling_handler_sig_terminate();
    }
#endif
}

static void profiling_handler_ex_hook_after(void)
{
    if (!context.profiling_handler.profiler || context.profiling_handler.paused) {
        return;
    }

#ifdef USE_SIGNAL
    context.profiling_handler.sig_handling.probing = 1;
#endif

    context.profiling_handler.profiler->call_end(context.profiling_handler.profiler);

#ifdef USE_SIGNAL
    context.profiling_handler.sig_handling.probing = 0;
    if (context.profiling_handler.sig_handling.stop) {
        profiling_handler_sig_terminate();
    }
#endif

    if (
        !context.config.auto_start
        && !spx_php_is_main_fiber()
        && spx_php_current_traced_depth() == 1
    ) {
        context.profiling_handler.span_depth = 0;
        profiling_handler_stop();
    }
}

static void profiling_handler_fiber_switch(const void * from, const void * to)
{
    if (!context.profiling_handler.profiler) {
        return;
    }

    if (
        from == context.profiling_handler.fiber_ctx
        && to != context.profiling_handler.fiber_ctx
    ) {
        context.profiling_handler.paused = 1;
        if (context.profiling_handler.metric_collector) {
            spx_metric_collector_suspend(context.profiling_handler.metric_collector);
        }
    } else if (
        to == context.profiling_handler.fiber_ctx
        && from != context.profiling_handler.fiber_ctx
    ) {
        if (context.profiling_handler.metric_collector) {
            spx_metric_collector_resume(context.profiling_handler.metric_collector);
        }
        context.profiling_handler.paused = 0;
    }
}

static void profiling_handler_fiber_destroy(const void * destroying)
{
    if (
        context.profiling_handler.profiler
        && destroying == context.profiling_handler.fiber_ctx
    ) {
        context.profiling_handler.span_depth = 0;
        profiling_handler_stop();
    }
}

#ifdef USE_SIGNAL
static void profiling_handler_sig_terminate(void)
{
    profiling_handler_shutdown();

    _exit(
        context.profiling_handler.sig_handling.signo < 0 ?
            EXIT_SUCCESS : 128 + context.profiling_handler.sig_handling.signo
    );
}

static void profiling_handler_sig_handler(int signo)
{
    context.profiling_handler.sig_handling.handler_called++;
    if (context.profiling_handler.sig_handling.handler_called > 1) {
        return;
    }

    context.profiling_handler.sig_handling.signo = signo;

    if (context.profiling_handler.sig_handling.probing) {
        context.profiling_handler.sig_handling.stop = 1;

        return;
    }

    profiling_handler_sig_terminate();
}

static void profiling_handler_sig_set_handler(void)
{
    struct sigaction act;

    act.sa_handler = profiling_handler_sig_handler;
    act.sa_flags = 0;

    sigaction(SIGINT, &act, &context.profiling_handler.sig_handling.prev_handler.sigint);
    sigaction(SIGTERM, &act, &context.profiling_handler.sig_handling.prev_handler.sigterm);

    context.profiling_handler.sig_handling.handler_set = 1;
}

static void profiling_handler_sig_unset_handler(void)
{
    if (!context.profiling_handler.sig_handling.handler_set) {
        return;
    }

    sigaction(SIGINT, &context.profiling_handler.sig_handling.prev_handler.sigint, NULL);
    sigaction(SIGTERM, &context.profiling_handler.sig_handling.prev_handler.sigterm, NULL);

    context.profiling_handler.sig_handling.handler_set = 0;
}
#endif /* defined(USE_SIGNAL) */

static void http_ui_handler_init(void)
{
#ifndef ZTS
    spx_php_global_hooks_set(0);
#endif

    spx_php_execution_init(0);
    spx_php_execution_disable();
}

static void http_ui_handler_shutdown(void)
{
    http_ui_handle_request(context.config.ui_uri);

    spx_php_execution_shutdown();

#ifndef ZTS
    spx_php_global_hooks_unset();
#endif
}

static void http_ui_handle_request(const char * ui_uri)
{
    if (!ui_uri) {
        goto error_404;
    }

    if (
        ui_uri[0] == 0
        || 0 == strcmp(ui_uri, "/")
    ) {
        ui_uri = "/index.html";
    }

    if (ui_uri[0] != '/') {
        goto error_404;
    }

    if (0 == http_ui_handle_data_request(SPX_G(data_dir), ui_uri)) {
        return;
    }

    char local_file_absolute_path[PATH_MAX];

    if (
        spx_utils_resolve_confined_file_absolute_path(
            SPX_G(http_ui_assets_dir),
            ui_uri,
            NULL,
            local_file_absolute_path,
            sizeof(local_file_absolute_path)
        ) == NULL
    ) {
        goto error_404;
    }

    if (0 == http_ui_handle_static_file(local_file_absolute_path)) {
        return;
    }

error_404:
    spx_php_output_add_header_line("HTTP/1.1 404 Not Found");
    spx_php_output_add_header_line("Content-Type: text/plain");
    spx_php_output_send_headers();

    spx_php_output_direct_print("File not found.\n");
}

static int http_ui_handle_data_request(const char * data_dir, const char *relative_path)
{
    if (0 == strcmp(relative_path, "/data/metrics")) {
        spx_php_output_add_header_line("HTTP/1.1 200 OK");
        spx_php_output_add_header_line("Content-Type: application/json");
        spx_php_output_send_headers();

        spx_php_output_direct_print("{\"results\": [\n");

        SPX_METRIC_FOREACH(i, {
            if (i > 0) {
                spx_php_output_direct_print(",");
            }

            spx_php_output_direct_print("{");

            spx_php_output_direct_printf("\"key\": \"%s\",", spx_metric_info[i].key);
            spx_php_output_direct_printf("\"short_name\": \"%s\",", spx_metric_info[i].short_name);
            spx_php_output_direct_printf("\"name\": \"%s\",", spx_metric_info[i].name);

            spx_php_output_direct_print("\"type\": \"");
            switch (spx_metric_info[i].type) {
                case SPX_FMT_TIME:
                    spx_php_output_direct_print("time");
                    break;

                case SPX_FMT_MEMORY:
                    spx_php_output_direct_print("memory");
                    break;

                case SPX_FMT_QUANTITY:
                    spx_php_output_direct_print("quantity");
                    break;

                default:
                    ;
            }

            spx_php_output_direct_print("\",");

            spx_php_output_direct_printf("\"releasable\": %d", spx_metric_info[i].releasable);

            spx_php_output_direct_print("}\n");
        });

        spx_php_output_direct_print("]}\n");

        return 0;
    }

    if (0 == strcmp(relative_path, "/data/reports/metadata")) {
        spx_php_output_add_header_line("HTTP/1.1 200 OK");
        spx_php_output_add_header_line("Content-Type: application/json");
        spx_php_output_send_headers();

        spx_php_output_direct_print("{\"results\": [\n");

        spx_reporter_full_metadata_list_files(
            data_dir,
            http_ui_list_metadata_files_callback
        );

        spx_php_output_direct_print("]}\n");

        return 0;
    }

    const char * get_report_metadata_uri = "/data/reports/metadata/";
    if (spx_utils_str_starts_with(relative_path, get_report_metadata_uri)) {
        char file_name[PATH_MAX];
        if (
            spx_reporter_full_build_metadata_file_name(
                data_dir,
                relative_path + strlen(get_report_metadata_uri) - 1,
                file_name,
                sizeof(file_name)
            ) == NULL
        ) {
            return -1;
        }

        return http_ui_handle_static_file(file_name);
    }

    const char * get_report_uri = "/data/reports/get/";
    if (spx_utils_str_starts_with(relative_path, get_report_uri)) {
        char file_name[PATH_MAX];
        if (
            spx_reporter_full_build_file_name(
                data_dir,
                relative_path + strlen(get_report_uri) - 1,
                SPX_OUTPUT_STREAM_COMPRESSION_BEST,
                file_name,
                sizeof(file_name)
            ) == NULL &&
                spx_reporter_full_build_file_name(
                    data_dir,
                    relative_path + strlen(get_report_uri) - 1,
                    SPX_OUTPUT_STREAM_COMPRESSION_GZIP,
                    file_name,
                    sizeof(file_name)
                ) == NULL
        ) {
            return -1;
        }

        return http_ui_handle_static_file(file_name);
    }

    if (0 == strcmp(relative_path, "/data/reports/delete_all")) {
        if (
          spx_reporter_full_delete_all_reports(data_dir) != 0
        ) {
          return -1;
        }

        spx_php_output_add_header_line("HTTP/1.1 200 OK");
        spx_php_output_add_header_line("Content-Type: application/json");
        spx_php_output_send_headers();

        spx_php_output_direct_print("{\"success\": true}\n");

        return 0;
    }

    const char * delete_report_uri = "/data/reports/delete/";
    if (spx_utils_str_starts_with(relative_path, delete_report_uri)) {
        if (
          spx_reporter_full_delete_report(
            data_dir,
            relative_path + strlen(delete_report_uri) - 1
          ) != 0
        ) {
          return -1;
        }

        spx_php_output_add_header_line("HTTP/1.1 200 OK");
        spx_php_output_add_header_line("Content-Type: application/json");
        spx_php_output_send_headers();

        spx_php_output_direct_print("{\"success\": true}\n");

        return 0;
    }

    return -1;
}

static int http_ui_handle_static_file(const char * file_name)
{
    FILE * fp = fopen(file_name, "rb");
    if (!fp) {
        return -1;
    }

    char suffix[32];
    int suffix_offset = strlen(file_name) - (sizeof(suffix) - 1);
    snprintf(
        suffix,
        sizeof(suffix),
        "%s",
        file_name + (suffix_offset < 0 ? 0 : suffix_offset)
    );

    const int gz_compressed = spx_utils_str_ends_with(suffix, ".gz");
    const int zstd_compressed = spx_utils_str_ends_with(suffix, ".zst");
    const int compressed = gz_compressed || zstd_compressed;
    if (compressed) {
        *strrchr(suffix, '.') = 0;
    }

    const char * content_type = "application/octet-stream";
    if (spx_utils_str_ends_with(suffix, ".html")) {
        content_type = "text/html; charset=utf-8";
    } else if (spx_utils_str_ends_with(suffix, ".css")) {
        content_type = "text/css";
    } else if (spx_utils_str_ends_with(suffix, ".js")) {
        content_type = "application/javascript";
    } else if (spx_utils_str_ends_with(suffix, ".json")) {
        content_type = "application/json";
    }

    spx_php_output_add_header_line("HTTP/1.1 200 OK");
    spx_php_output_add_header_linef("Content-Type: %s", content_type);
    if (compressed) {
        if (gz_compressed) {
            spx_php_output_add_header_line("Content-Encoding: gzip");
        } else if (zstd_compressed) {
            spx_php_output_add_header_line("Content-Encoding: zstd");
        }
    }

    fseek(fp, 0L, SEEK_END);
    spx_php_output_add_header_linef("Content-Length: %ld", ftell(fp));
    rewind(fp);

    spx_php_output_send_headers();

    http_ui_read_stream_content(fp, spx_php_output_direct_write);
    fclose(fp);

    return 0;
}

static void http_ui_list_metadata_files_callback(const char * file_name, size_t count)
{
    if (count > 0) {
        spx_php_output_direct_print(",");
    }

    FILE * fp = fopen(file_name, "r");
    if (!fp) {
        return;
    }

    http_ui_read_stream_content(fp, spx_php_output_direct_write);
    fclose(fp);
}

static void http_ui_read_stream_content(FILE * stream, size_t (*callback) (const void * ptr, size_t len))
{
    char buf[8 * 1024];
    while (1) {
        size_t read = fread(buf, 1, sizeof(buf), stream);
        callback(buf, read);

        if (read < sizeof(buf)) {
            break;
        }
    }
}
