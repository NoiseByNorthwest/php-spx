--TEST--
Fiber suspend time (fs) and suspend count (fc) metrics (PHP 8.1+)
--SKIPIF--
<?php
if (version_compare(PHP_VERSION, '8.1.0') < 0) {
    die('skip this test is for PHP 8.1+ only');
}
?>
--INI--
log_errors=on
spx.data_dir="{PWD}/tmp_data_dir_fiber_suspend_metrics"
--ENV--
return <<<END
SPX_ENABLED=1
SPX_AUTO_START=0
SPX_METRICS=wt,fs,fc
SPX_BUILTINS=0
SPX_REPORT=full
END;
--FILE--
<?php
function yield_twice(): void {
    Fiber::suspend();
    Fiber::suspend();
}

function cpu_work(): void {
    $acc = 0;
    for ($i = 0; $i < 10000; $i++) {
        $acc += $i;
    }
    if ($acc === -1) {
        echo $acc;
    }
}

$key = null;
$fa = new Fiber(function () use (&$key) {
    spx_profiler_start();
    cpu_work();
    yield_twice();
    $key = spx_profiler_stop();
});

$fa->start();
usleep(30_000);
$fa->resume();
usleep(30_000);
$fa->resume();

$dataDir = ini_get('spx.data_dir');
$meta = json_decode((string) file_get_contents("$dataDir/$key.json"), true);
$mIdx = array_flip($meta['enabled_metrics']);

$profileFile = "$dataDir/$key.txt.zst";
if (file_exists($profileFile)) {
    $raw = shell_exec('zstdcat ' . escapeshellarg($profileFile));
} else {
    $profileFile = "$dataDir/$key.txt.gz";
    $raw = shell_exec('zcat ' . escapeshellarg($profileFile));
}

$cur = array_fill(0, count($meta['enabled_metrics']), 0.0);
$inEvents = false;
foreach (explode("\n", (string) $raw) as $line) {
    if ($line === '[events]') { $inEvents = true; continue; }
    if ($line === '[functions]') { break; }
    if (!$inEvents || $line === '') { continue; }
    $parts = explode('|', $line);
    $deltas = str_starts_with($parts[0], '-') ? array_slice($parts, 1) : array_slice($parts, 2);
    foreach ($deltas as $idx => $d) {
        if ($d !== '' && isset($cur[$idx])) {
            $cur[$idx] = str_starts_with($d, 'a') ? (float) substr($d, 1) : $cur[$idx] + (float) $d;
        }
    }
}

$wt = $cur[$mIdx['wt']];
$fs = $cur[$mIdx['fs']];
$fc = $cur[$mIdx['fc']];

if ($fc !== 2.0 || $fs < 40_000_000 || $fs > $wt) {
    echo "FAIL wt=$wt fs=$fs fc=$fc\n";
} else {
    echo "OK fc=" . (int) $fc . "\n";
}
?>
--EXPECT--
OK fc=2
--CLEAN--
<?php
exec(sprintf('rm -rf %s', escapeshellarg(__DIR__ . '/tmp_data_dir_fiber_suspend_metrics')));
?>
