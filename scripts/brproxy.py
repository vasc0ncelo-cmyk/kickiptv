#!/usr/bin/env python3
# Acha proxies HTTP publicos do Brasil que deixam passar ate o painel. Uso: brproxy.py "<url player_api com login>"  -> imprime um proxy por linha (os que funcionaram)
import sys, json, subprocess, urllib.request
from concurrent.futures import ThreadPoolExecutor
api = sys.argv[1]
cand = []
def get(u):
    try: return urllib.request.urlopen(urllib.request.Request(u, headers={"User-Agent": "Mozilla/5.0"}), timeout=20).read().decode("utf-8", "replace")
    except Exception as e: sys.stderr.write("fonte falhou: %s\n" % u.split("?")[0]); return ""
for ln in get("https://api.proxyscrape.com/v2/?request=getproxies&protocol=http&country=BR&timeout=8000&proxy_format=ipport&format=text").split():
    if ":" in ln: cand.append(ln.strip())
try:
    for p in json.loads(get("https://proxylist.geonode.com/api/proxy-list?limit=300&page=1&sort_by=lastChecked&sort_type=desc&country=BR&protocols=http,https") or "{}").get("data", []):
        cand.append("%s:%s" % (p["ip"], p["port"]))
except Exception: pass
cand = list(dict.fromkeys(cand))
sys.stderr.write("proxies candidatos (BR): %d\n" % len(cand))
def test(p):
    try:
        r = subprocess.run(["curl", "-sS", "-m", "15", "-x", "http://" + p, "-A", "VLC/3.0.20 LibVLC/3.0.20", api], capture_output=True, timeout=25)
        return p if b"user_info" in r.stdout[:600] else None
    except Exception: return None
with ThreadPoolExecutor(60) as ex:
    ok = [p for p in ex.map(test, cand) if p]
sys.stderr.write("proxies que chegam no painel: %d\n" % len(ok))
print("\n".join(ok))
