--TEST--
"full" report custom metadata: HTTP request not profiled
--CGI--
--INI--
spx.http_enabled=1
spx.http_key="dev"
spx.http_ip_whitelist="127.0.0.1"
log_errors=on
--ENV--
return <<<END
REMOTE_ADDR=127.0.0.1
REQUEST_URI=/
END;
--GET--
foo=bar
--FILE--
<?php
spx_profiler_full_report_set_custom_metadata_str('foo');

echo 'Normal output';
?>
--EXPECTF--
%ANotice: SPX: spx_profiler_full_report_set_custom_metadata_str(): profiling is not started in %s on line 2
Normal output
