# SPX web UI

The web UI is served by the SPX extension itself. It has two pages:

- the [control panel](#control-panel), to enable profiling for your browser session and list
  the stored reports,
- the [analysis screen](#analysis-screen), to explore one report.

The screenshots below come from a small PHP application (a fake catalog page built on a
framework, an ORM and a template engine) and a CLI batch script, both profiled with SPX.

## Opening the web UI

With the [private environment](../README.md#private-environment) configuration and your
application served at `http://localhost`, open:

```
http://localhost/?SPX_KEY=dev&SPX_UI_URI=/
```

The page stores `SPX_KEY` in a cookie and redirects to `?SPX_UI_URI=/`, so the key does not
stay in the address bar. See
[Serving and accessing the web UI](../README.md#serving-and-accessing-the-web-ui) for
worker-based servers (FrankenPHP...) and for the requirements on `spx.http_*` settings.

Only recent Chromium-based browsers and Firefox are supported.

## Control panel

![Control panel](web-ui/control-panel.png)

### Profiling settings

Every setting is saved in a cookie, so it only applies to your browser on the current domain.
Other clients are not profiled.

| Setting | Cookie | Description |
|---|---|---|
| Enabled | `SPX_ENABLED` | Profiles every request sent by your browser. Refresh the page you want to profile, then come back to the control panel. |
| Automatic start | `SPX_AUTO_START` | When disabled, profiling only runs between `spx_profiler_start()` and `spx_profiler_stop()` calls in your code. |
| Profile internal functions | `SPX_BUILTINS` | Also records PHP internal functions (`strlen()`, `preg_match()`...), script compilations, GC runs and request shutdown. This adds overhead and skews wall time. |
| Sampling | `SPX_SAMPLING_PERIOD` | Records the call stack at a fixed period instead of every call. Use it for long or CPU-intensive scripts, to keep reports small. |
| Max profiling depth | `SPX_DEPTH` | Calls deeper than this level are aggregated into their caller. |
| Additional metrics | `SPX_METRICS` | Metrics collected in addition to wall time and Zend Engine memory usage (CPU time, object count, I/O...). Multiple selection with Ctrl (Cmd on macOS) / Shift. |

The settings other than _Enabled_ are under _Advanced configuration_.

### Command line prefix

The _Command line prefix_ field turns the current settings into environment variables. Paste it
before a PHP command to profile a CLI script with the same configuration and get a report in
the list below:

```sh
SPX_ENABLED=1 SPX_REPORT=full SPX_METRICS=ct,zo php bin/console app:import
```

### Report list

![Report list with the export menu open](web-ui/report-list.png)

Each profiled request or script adds a row. Click a column header to sort, click a row to open
its [analysis screen](#analysis-screen).

| Column | Content |
|---|---|
| Date | Start of the profiled request or script. |
| HTTP Host | `Host` header, `n/a` for CLI scripts. |
| Request / Command | HTTP method and URI, or the command line. |
| Host | Machine host name. |
| Custom metadata | String set by the script with `spx_profiler_full_report_set_custom_metadata_str()`. |
| Wall time / Memory | Total duration and peak memory usage. |
| Metrics | Collected metrics (`wt` wall time, `zm` Zend Engine memory, `ct` CPU time...). |
| Recorded | Number of recorded calls, or samples for a sampled report. |

The _Actions_ column has:

- **Export**: downloads the report for another tool:
  - _callgrind_: KCachegrind, QCachegrind, `callgrind_annotate`,
  - _pprof_: `go tool pprof`, Speedscope,
  - _Trace Event Format_: Perfetto, `chrome://tracing`, Chrome DevTools.
- **🗑️**: deletes the report, after a confirmation.

**Delete all reports**, above the table, deletes every stored report, after a confirmation.

## Analysis screen

![Analysis screen](web-ui/analysis-screen.png)

[Click here for a live demo of the analysis screen](https://noisebynorthwest.github.io/php-spx/demo/report.html?key=demo)

The report is downloaded and indexed in the browser before the screen shows up. A progress
dialog follows the two steps (call list, then call range tree). Reports with several million
calls are supported. If a report is too large, profile again with sampling.

From top to bottom:

1. the toolbar: [metric selector](#metric-selector), [color scheme](#color-scheme) and
   [search box](#search),
2. the [overview](#overview) of the whole report,
3. the [timeline](#timeline) of the selected time range,
4. the [flat profile](#flat-profile) and the [flame graph](#flame-graph) of the selected time
   range.

The horizontal bar under the timeline and the vertical bar between the flat profile and the
flame graph are splitters: drag them to resize the panels.

All panels share the same state: the selected metric, the selected time range, the color
scheme, the highlighted function and the search query.

### Metric selector

The drop-down at the top left selects the analyzed metric. It lists the metrics collected
for this report. The timeline bars always use wall time for their position and width, the
other panels show the selected metric.

For any metric other than wall time, the overview and the bottom of the timeline plot its
value over time. For CPU time and idle time, the plot shows the rate (metric time per wall
time) instead of the cumulative value.

![Zend Engine memory usage of the batch script](web-ui/metric-memory.png)

Above, the batch script fills an in-memory index and flushes it every 10,000 rows: the plot
shows the memory going up then dropping at each flush. The flat profile is sorted by increasing
exclusive cost: the functions that free memory come first, with a negative cost and a blue bar.

Metrics that measure a resource that can be released (memory usage, object count, GC root
buffer, process RSS) are not available in the flame graph.

### Color scheme

The _Color scheme_ link opens a panel to pick how functions are colored in every widget:

| Mode | Color |
|---|---|
| `auto_category` (default) | Derived from the top-level namespace: `App\Controller\...` and `App\Pricing\...` share a hue. Global functions all share one color. |
| `metric_cost` | Derived from the function cost for the selected metric, on a logarithmic scale from the cheapest to the most expensive call of the report: green for cheap, then yellow, then red for expensive. Only the very cheapest calls reach cyan and blue. The flame graph uses a red to yellow gradient based on depth and cost. |
| `custom_category` | Color of the first category matching the function name. Functions in no category are gray. |

![metric_cost mode, light theme](web-ui/light-theme-metric-cost.png)

#### Custom categories

![Color scheme panel](web-ui/color-scheme.png)

In the same panel, **Add new category** creates a category. Each one has a color, a name and
a list of patterns, one per line, using the same syntax as the [search box](#search). Use the
arrows to change the order (the first matching category wins) and ✖ to delete it.

Categories are saved in the browser `localStorage`, so they apply to all the reports you open
in this browser.

![Timeline, flat profile and flame graph in custom_category mode](web-ui/custom-categories.png)

Above, the database layer (`Orm\`) is red, templates (`Template\`) blue, the framework
(`Framework\`, `Psr\`) yellow and the application code (`/^App\\/`) green.

### Search

The search box filters functions by name, case-insensitively:

| Query | Matches |
|---|---|
| `Repository` | names containing `Repository` |
| `Template\*::render*` | glob: `*` any sequence, `?` any character |
| `/^App\\.*Controller/` | regular expression between slashes |

Matching functions are drawn in pink in the timeline and the flame graph, and the flat profile
only lists them (without the 100-row limit). **X** clears the query.

![Search for Repository](web-ui/search.png)

### Overview

![Overview](web-ui/overview.png)

The overview shows the whole report, one line per call, stacked by depth. The green rectangle
is the selected time range shown by the other panels.

- Click or drag: moves the selected range, centered on the pointer.
- Drag an edge of the rectangle (the pointer becomes a resize arrow): moves this boundary.

### Timeline

![Timeline with a hovered call](web-ui/timeline.png)

The timeline shows each call of the selected time range as a bar: its position and width are
its start time and wall time, its row is its call depth.

- Mouse wheel: zoom in (down) and out (up) around the pointer.
- Middle button vertical drag: zoom too.
- Left button drag: pans the time range horizontally and the call stack vertically, for deep stacks.
- Hover a call: shows its function, depth, and inclusive / exclusive cost for the selected
  metric in the bottom left corner.
- Click a call: [highlights](#function-highlighting) its function and keeps its details on
  screen. The details text can be selected and copied. Click an empty area to release it.
- Double click a call: zooms to its time range.

![Zoom on the second half of the request](web-ui/zoom.png)

Calls shorter than one pixel are not drawn. The shaded bands behind the bars show the
maximum call depth over each part of the range, including these hidden calls. After each
zoom or pan, the timeline is first drawn at a low level of detail, then refined over about
half a second.

### Flat profile

![Flat profile](web-ui/flat-profile.png)

The flat profile aggregates every function called in the selected time range:

| Column | Content |
|---|---|
| Function | Function name. A `@N` suffix means the function is recursive, with up to N nested calls. |
| Called / Samples | Number of calls, or samples for a sampled report. |
| Percentage | Inclusive and exclusive cost relative to the selected time range, with a bar. |
| Value | Inclusive and exclusive cost. |
| Value per call | Same, divided by the number of calls. |

The _inclusive_ cost of a function includes the functions it calls, the _exclusive_ cost does
not.

Click a column header to sort, click it again to reverse the order. The table is sorted by
exclusive cost by default and shows the 100 most expensive functions. Click a function name to
[highlight](#function-highlighting) it.

### Flame graph

![Flame graph with a hovered node](web-ui/flamegraph.png)

The [flame graph](https://www.brendangregg.com/flamegraphs.html) merges identical call
stacks of the selected time range. Each box is a function in a given call path, its width is its
inclusive cost for the selected metric. Callees are stacked on top of their caller, so wide
boxes with a narrow top show where the cost is spent.

- Hover a box: shows its function, depth, number of calls (or samples) and inclusive cost.
- Click a box: [highlights](#function-highlighting) its function. Click an empty area to clear it.

### Function highlighting

![DiscountRule::apply highlighted](web-ui/function-highlight.png)

Clicking a function in the timeline, the flat profile or the flame graph highlights it in all
panels: its calls keep their color, brightened in the dark theme, and every other function
is dimmed. Above, `App\Pricing\DiscountRule::apply` is highlighted. Click an empty area of
the timeline or the flame graph to clear it.

### Sampled reports

![Sampled report](web-ui/sampled-report.png)

A report recorded with sampling has the same layout. The _Called_ column becomes _Samples_,
_Value per call_ becomes _Value per sample_, and calls shorter than the sampling period can be
missing or merged with their neighbors.

### Theme

The UI follows the light or dark color scheme of the operating system. The screenshots in
this page use the dark one, except the [`metric_cost`](#color-scheme) one.
