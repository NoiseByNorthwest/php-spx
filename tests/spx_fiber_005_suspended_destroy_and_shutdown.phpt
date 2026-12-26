--TEST--
Suspended owning fiber destruction and request shutdown exclude foreign metrics (PHP 8.1+)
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
SPX_BUILTINS=0
SPX_REPORT=trace
SPX_TRACE_FILE=/dev/stdout
SPX_TRACE_SAFE=1
END;
--FILE--
<?php
$objects = [];

function alloc_one(): void {
    global $objects;
    $objects[] = new stdClass();
}

function alloc_many(int $n): void {
    global $objects;
    for ($i = 0; $i < $n; $i++) {
        $objects[] = new stdClass();
    }
}

// Case 1: suspended owning fiber is destroyed without resuming
$fa = new Fiber(function () {
    spx_profiler_start();
    alloc_one();
    Fiber::suspend();
});
$fa->start();
alloc_many(10);
unset($fa);

// Case 2: suspended owning fiber remains alive until request shutdown (RSHUTDOWN)
$fc = new Fiber(function () {
    spx_profiler_start();
    alloc_one();
    alloc_one();
    Fiber::suspend();
});
$fc->start();
alloc_many(20);
?>
--EXPECTF--
 ZE object count                |
 Cum.     | Inc.     | Exc.     | Depth    | Line     | Function
----------+----------+----------+----------+----------+----------
        0 |        0 |        0 |        1 |        0 | +%s
        0 |        0 |        0 |        2 |       19 |  +alloc_one
        1 |        1 |        1 |        2 |        0 |  -alloc_one
        1 |        1 |        0 |        1 |        0 | -%s

SPX trace file: /dev/stdout
 ZE object count                |
 Cum.     | Inc.     | Exc.     | Depth    | Line     | Function
----------+----------+----------+----------+----------+----------
        0 |        0 |        0 |        1 |        0 | +%s
        0 |        0 |        0 |        2 |       29 |  +alloc_one
        1 |        1 |        1 |        2 |        0 |  -alloc_one
        1 |        0 |        0 |        2 |       30 |  +alloc_one
        2 |        1 |        1 |        2 |        0 |  -alloc_one
        2 |        2 |        0 |        1 |        0 | -%s

SPX trace file: /dev/stdout
