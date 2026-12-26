--TEST--
Dynamic fiber shadow stack growth beyond initial 64-frame capacity (PHP 8.1+)
--SKIPIF--
<?php
if (version_compare(PHP_VERSION, '8.1.0') < 0) {
    die('skip this test is for PHP 8.1+ only');
}
?>
--INI--
log_errors=on
spx.data_dir="{PWD}/tmp_data_dir_fiber_deep_stack"
--ENV--
return <<<END
SPX_ENABLED=1
SPX_AUTO_START=0
SPX_METRICS=zo
SPX_BUILTINS=0
SPX_REPORT=full
END;
--FILE--
<?php
$objects = [];

function deep_recurse(int $n): void {
    global $objects;
    if ($n === 0) {
        Fiber::suspend();
        $objects[] = new stdClass();
        return;
    }
    deep_recurse($n - 1);
}

$key = null;
$fa = new Fiber(function () use (&$key) {
    spx_profiler_start();
    deep_recurse(80);
    $key = spx_profiler_stop();
});

$fb = new Fiber(function () {
    global $objects;
    for ($i = 0; $i < 15; $i++) {
        $objects[] = new stdClass();
    }
});

$fa->start();
$fb->start();
$fa->resume();

$dataDir = ini_get('spx.data_dir');
$meta = json_decode((string) file_get_contents("$dataDir/$key.json"), true);
// 1 fiber closure + 81 deep_recurse frames = 82 calls
echo "calls=" . $meta['call_count'] . "\n";
?>
--EXPECT--
calls=82
--CLEAN--
<?php
exec(sprintf('rm -rf %s', escapeshellarg(__DIR__ . '/tmp_data_dir_fiber_deep_stack')));
?>
