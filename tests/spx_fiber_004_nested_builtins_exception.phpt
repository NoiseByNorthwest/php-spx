--TEST--
Nested fibers, builtins tracing, and uncaught exception escaping owning fiber (PHP 8.1+)
--SKIPIF--
<?php
if (version_compare(PHP_VERSION, '8.1.0') < 0) {
    die('skip this test is for PHP 8.1+ only');
}
?>
--INI--
log_errors=on
--ENV--
return <<<END
SPX_ENABLED=1
SPX_AUTO_START=0
SPX_METRICS=zo
SPX_BUILTINS=1
SPX_REPORT=trace
SPX_TRACE_FILE=/dev/stdout
SPX_TRACE_SAFE=1
END;
--FILE--
<?php
$objects = [];

function owner_step(): string {
    global $objects;
    $objects[] = new stdClass();
    return strtoupper('hello');
}

function nested_c_work(): void {
    global $objects;
    for ($i = 0; $i < 5; $i++) {
        $objects[] = new stdClass();
    }
    Fiber::suspend();
    for ($i = 0; $i < 5; $i++) {
        $objects[] = new stdClass();
    }
}

$fa = new Fiber(function () {
    spx_profiler_start();
    owner_step();
    Fiber::suspend();
    throw new RuntimeException('boom');
});

$fb = new Fiber(function () {
    $fc = new Fiber(function () {
        nested_c_work();
    });
    $fc->start();
    $fc->resume();
});

$fa->start();
$fb->start();
try {
    $fa->resume();
} catch (RuntimeException $e) {
    echo "caught:" . $e->getMessage() . "\n";
}

// Span must have been cleanly released when $fa terminated via uncaught exception
spx_profiler_start();
owner_step();
spx_profiler_stop();
?>
--EXPECTF--
 ZE object count                |
 Cum.     | Inc.     | Exc.     | Depth    | Line     | Function
----------+----------+----------+----------+----------+----------
        0 |        0 |        0 |        1 |        0 | +%s
        0 |        0 |        0 |        2 |       22 |  +spx_profiler_start
        0 |        0 |        0 |        2 |        0 |  -spx_profiler_start
        0 |        0 |        0 |        2 |       23 |  +owner_step
        1 |        0 |        0 |        3 |        7 |   +strtoupper
        1 |        0 |        0 |        3 |        0 |   -strtoupper
        1 |        1 |        1 |        2 |        0 |  -owner_step
        1 |        0 |        0 |        2 |       24 |  +Fiber::suspend
        1 |        0 |        0 |        2 |        0 |  -Fiber::suspend
        2 |        0 |        0 |        2 |       25 |  +Exception::__construct
        2 |        0 |        0 |        2 |        0 |  -Exception::__construct
        2 |        2 |        1 |        1 |        0 | -%s

SPX trace file: /dev/stdout
caught:boom
 ZE object count                |
 Cum.     | Inc.     | Exc.     | Depth    | Line     | Function
----------+----------+----------+----------+----------+----------
        0 |        0 |        0 |        1 |        0 | +%s
        0 |        0 |        0 |        2 |       45 |  +spx_profiler_start
        0 |        0 |        0 |        2 |        0 |  -spx_profiler_start
        0 |        0 |        0 |        2 |       46 |  +owner_step
        1 |        0 |        0 |        3 |        7 |   +strtoupper
        1 |        0 |        0 |        3 |        0 |   -strtoupper
        1 |        1 |        1 |        2 |        0 |  -owner_step
        1 |        0 |        0 |        2 |       47 |  +spx_profiler_stop
        1 |        0 |        0 |        2 |        0 |  -spx_profiler_stop
        1 |        1 |        0 |        1 |        0 | -%s

SPX trace file: /dev/stdout
