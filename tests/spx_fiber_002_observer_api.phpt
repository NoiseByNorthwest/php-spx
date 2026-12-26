--TEST--
Fiber profiling span and metric isolation (PHP 8.2+, observer API)
--SKIPIF--
<?php
if (version_compare(PHP_VERSION, '8.2.0') < 0) {
    die('skip this test is for PHP 8.2+ only');
}
?>
--INI--
log_errors=on
spx.use_observer_api=1
--ENV--
return <<<END
SPX_ENABLED=1
SPX_AUTO_START=0
SPX_METRICS=zo
SPX_BUILTINS=0
SPX_REPORT=trace
SPX_TRACE_FILE=/dev/stdout
SPX_TRACE_SAFE=1
END;
--FILE--
<?php
$objects = [];

function fiber_a_before_suspend() {
    global $objects;
    $objects[] = new stdClass();
}

function fiber_a_after_resume() {
    global $objects;
    $objects[] = new stdClass();
}

function fiber_b_work() {
    global $objects;
    // Must not pollute Fiber A's trace or object count
    for ($i = 0; $i < 10; $i++) {
        $objects[] = new stdClass();
    }
}

$fa = new Fiber(function () {
    spx_profiler_start();
    fiber_a_before_suspend();
    Fiber::suspend();
    fiber_a_after_resume();
    spx_profiler_stop();
});

$fb = new Fiber(function () {
    // Non-owning fiber calls must be safely ignored
    spx_profiler_start();
    fiber_b_work();
    spx_profiler_stop();
});

$fa->start();
$fb->start();
$fa->resume();

// Also verify a fiber terminating without calling spx_profiler_stop() releases the span
$fc = new Fiber(function () {
    spx_profiler_start();
    fiber_a_before_suspend();
    Fiber::suspend();
});
$fc->start();
$fc->resume();

// Main fiber can start a new span cleanly afterwards
spx_profiler_start();
fiber_a_after_resume();
spx_profiler_stop();
?>
--EXPECTF--
 ZE object count                |
 Cum.     | Inc.     | Exc.     | Depth    | Line     | Function
----------+----------+----------+----------+----------+----------
        0 |        0 |        0 |        1 |        0 | +%s
        0 |        0 |        0 |        2 |       24 |  +fiber_a_before_suspend
        1 |        1 |        1 |        2 |        0 |  -fiber_a_before_suspend
        1 |        0 |        0 |        2 |       26 |  +fiber_a_after_resume
        2 |        1 |        1 |        2 |        0 |  -fiber_a_after_resume
        2 |        2 |        0 |        1 |        0 | -%s

SPX trace file: /dev/stdout
 ZE object count                |
 Cum.     | Inc.     | Exc.     | Depth    | Line     | Function
----------+----------+----------+----------+----------+----------
        0 |        0 |        0 |        1 |        0 | +%s
        0 |        0 |        0 |        2 |       44 |  +fiber_a_before_suspend
        1 |        1 |        1 |        2 |        0 |  -fiber_a_before_suspend
        1 |        1 |        0 |        1 |        0 | -%s

SPX trace file: /dev/stdout
 ZE object count                |
 Cum.     | Inc.     | Exc.     | Depth    | Line     | Function
----------+----------+----------+----------+----------+----------
        0 |        0 |        0 |        1 |        0 | +%s
        0 |        0 |        0 |        2 |       52 |  +fiber_a_after_resume
        1 |        1 |        1 |        2 |        0 |  -fiber_a_after_resume
        1 |        1 |        0 |        1 |        0 | -%s

SPX trace file: /dev/stdout
