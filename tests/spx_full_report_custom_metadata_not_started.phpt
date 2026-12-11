--TEST--
"full" report custom metadata: profiling not started
--INI--
log_errors=on
spx.data_dir="{PWD}/tmp_data_dir_full_report_custom_metadata_not_started"
--ENV--
return <<<END
SPX_ENABLED=1
SPX_AUTO_START=0
SPX_REPORT=full
END;
--FILE--
<?php
spx_profiler_full_report_set_custom_metadata_str('before start');

spx_profiler_start();
spx_profiler_stop();

spx_profiler_full_report_set_custom_metadata_str('after stop');

echo 'Normal output';
?>
--EXPECTF--
PHP Notice:  SPX: spx_profiler_full_report_set_custom_metadata_str(): profiling is not started in %s on line 2

Notice: SPX: spx_profiler_full_report_set_custom_metadata_str(): profiling is not started in %s on line 2
PHP Notice:  SPX: spx_profiler_full_report_set_custom_metadata_str(): profiling is not started in %s on line 7

Notice: SPX: spx_profiler_full_report_set_custom_metadata_str(): profiling is not started in %s on line 7
Normal output
--CLEAN--
<?php

exec(sprintf('rm -rf %s', escapeshellarg(__DIR__ . '/tmp_data_dir_full_report_custom_metadata_not_started')));

?>
