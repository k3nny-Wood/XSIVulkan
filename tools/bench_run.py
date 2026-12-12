# Speed test of the Vulkan viewport on vk_bench.scn (bench_scene.py): every frame is set and the views are redrawn
# (Application.Refresh), timed here and by XsiVkStats. Run inside Softimage; the Camera view must be in XsiVulkan mode.
import time, json, os
REPORT = os.path.join(os.environ.get('TEMP', ''), 'xsivk_report.txt')
def last_stats():
    try: text = open(REPORT).read()
    except IOError: return ''
    i = text.rfind('--- redraw statistics')
    return text[i:] if i >= 0 else ''
RUNS = 3
TESTS = (('orbit (camera moves, scene still)', 1, 120), ('animation (camera still, 40 objects move)', 121, 240))
def play(first, last):
    Application.SetValue('PlayControl.Current', first); Application.Refresh()
    Application.XsiVkStats()   # starts counting
    t = time.time()
    for f in range(first + 1, last + 1):
        Application.SetValue('PlayControl.Current', f)
        Application.Refresh()
    seconds = time.time() - t
    Application.XsiVkStats()   # stops and reports
    stats = last_stats()
    return seconds, stats
out = {}
play(1, 30)   # warm up: meshes uploaded, pipelines made
for name, a, b in TESTS:
    runs = []
    for r in range(RUNS):
        s, stats = play(a, b)
        runs.append({'ms_per_frame': 1000.0 * s / (b - a), 'fps': (b - a) / s, 'stats': stats})
    runs.sort(key=lambda x: x['ms_per_frame'])
    out[name] = {'median_ms_per_frame': runs[len(runs) // 2]['ms_per_frame'], 'median_fps': runs[len(runs) // 2]['fps'], 'runs': runs}
result = out
