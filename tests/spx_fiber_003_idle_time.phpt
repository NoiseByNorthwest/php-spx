--TEST--
Fiber idle time correction works independently of cpu_time metric (PHP 8.1+)
--SKIPIF--
<?php
if (version_compare(PHP_VERSION, '8.1.0') < 0) {
    die('skip this test is for PHP 8.1+ only');
}
?>
--INI--
log_errors=on
spx.data_dir="{PWD}/tmp_data_dir_fiber_idle_time"
--ENV--
return <<<END
SPX_ENABLED=1
SPX_AUTO_START=0
SPX_METRICS=wt,it
SPX_BUILTINS=0
SPX_REPORT=full
END;
--FILE--
<?php
function owner_work(): void {
    Fiber::suspend();
}

function sibling_cpu_burn(): void {
    $deadline = hrtime(true) + 60_000_000; // 60ms of pure CPU in another fiber
    $acc = 0;
    while (hrtime(true) < $deadline) {
        $acc = ($acc * 31 + 7) & 0x7fffffff;
    }
    if ($acc === -1) {
        echo $acc;
    }
}

$key = null;
$owner = new Fiber(function () use (&$key) {
    spx_profiler_start();
    owner_work();
    $key = spx_profiler_stop();
});

$sibling = new Fiber(function () {
    sibling_cpu_burn();
});

$owner->start();
$sibling->start();
$owner->resume();

$dataDir = ini_get('spx.data_dir');
$profileFile = "$dataDir/$key.txt.zst";
if (file_exists($profileFile)) {
    $raw = shell_exec('zstdcat ' . escapeshellarg($profileFile));
} else {
    $profileFile = "$dataDir/$key.txt.gz";
    $raw = shell_exec('zcat ' . escapeshellarg($profileFile));
}

$wt = 0.0;
$it = 0.0;
$inEvents = false;
foreach (explode("\n", (string) $raw) as $line) {
    if ($line === '[events]') {
        $inEvents = true;
        continue;
    }
    if ($line === '[functions]') {
        break;
    }
    if (!$inEvents || $line === '') {
        continue;
    }
    $parts = explode('|', $line);
    $deltas = str_starts_with($parts[0], '-') ? array_slice($parts, 1) : array_slice($parts, 2);
    if (isset($deltas[0]) && $deltas[0] !== '') {
        $wt = str_starts_with($deltas[0], 'a') ? (float) substr($deltas[0], 1) : $wt + (float) $deltas[0];
    }
    if (isset($deltas[1]) && $deltas[1] !== '') {
        $it = str_starts_with($deltas[1], 'a') ? (float) substr($deltas[1], 1) : $it + (float) $deltas[1];
    }
}

// Owner was suspended for >= 60ms while sibling burned CPU:
// idle time must still reflect the elapsed suspension time (>= 70% of wall time)
// even though cpu_time (ct) is NOT enabled.
if ($wt < 40_000_000 || $it < $wt * 0.70) {
    echo "FAIL wt=$wt it=$it\n";
} else {
    echo "OK\n";
}
?>
--EXPECT--
OK
--CLEAN--
<?php
exec(sprintf('rm -rf %s', escapeshellarg(__DIR__ . '/tmp_data_dir_fiber_idle_time')));
?>
