"""Drives Quixel Bridge (an Electron app started with --remote-debugging-port=9222) over the Chrome DevTools protocol.
   python tools/bridge_cdp.py eval "<js>"        run JavaScript in the page, print the result
   python tools/bridge_cdp.py shot out.png        screenshot of the window
   python tools/bridge_cdp.py text                visible text of the page"""
import base64, json, sys, urllib.request
import websocket

def connect(port=9222):
    pages = json.load(urllib.request.urlopen(f"http://127.0.0.1:{port}/json"))
    page = [p for p in pages if p["type"] == "page"][0]
    return websocket.create_connection(page["webSocketDebuggerUrl"], timeout=30, suppress_origin=True)

class Cdp:
    def __init__(self): self.ws = connect(); self.n = 0
    def call(self, method, **params):
        self.n += 1
        self.ws.send(json.dumps({"id": self.n, "method": method, "params": params}))
        while True:
            m = json.loads(self.ws.recv())
            if m.get("id") == self.n:
                if "error" in m: raise RuntimeError(m["error"])
                return m["result"]
    def js(self, expr):
        r = self.call("Runtime.evaluate", expression=expr, returnByValue=True, awaitPromise=True)
        if "exceptionDetails" in r: raise RuntimeError(r["exceptionDetails"])
        return r["result"].get("value")
    def shot(self, path):
        open(path, "wb").write(base64.b64decode(self.call("Page.captureScreenshot", format="png")["data"]))

if __name__ == "__main__":
    c = Cdp()
    if sys.argv[1] == "eval": print(json.dumps(c.js(sys.argv[2]), indent=1)[:20000])
    elif sys.argv[1] == "shot": c.shot(sys.argv[2])
    elif sys.argv[1] == "text": print(c.js("document.body.innerText")[:20000])
