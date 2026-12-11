"""Helpers on top of bridge_cdp: collection navigation, opening an asset by its catalogue id, download, export."""
import sys, time, json
sys.path.insert(0, 'tools')
from bridge_cdp import Cdp

class Bridge(Cdp):
    def click(self, x, y):
        for t in ("mouseMoved", "mousePressed", "mouseReleased"):
            self.call("Input.dispatchMouseEvent", type=t, x=x, y=y, button="left", clickCount=1)
    def click_text(self, pattern, nth=0):
        """clicks the nth element whose own text matches the regex"""
        box = self.js("""(() => { const re=new RegExp(%s,'i'); const els=[...document.querySelectorAll('*')].filter(e=>e.children.length==0 && re.test((e.innerText||'').trim()));
            if(!els.length) return null; const e=els[%d]||els[0]; e.scrollIntoView({block:'center'}); const b=e.getBoundingClientRect(); return [b.x+b.width/2,b.y+b.height/2]; })()""" % (json.dumps(pattern), nth))
        if not box: return False
        time.sleep(0.4); self.click(*box); return True
    def search(self, text):
        self.js("(() => { const i=document.querySelector('input[type=search]'); i.focus(); i.select(); return true; })()")
        self.call("Input.insertText", text=text)
        for t in ("keyDown", "keyUp"):
            self.call("Input.dispatchKeyEvent", type=t, key="Enter", code="Enter", windowsVirtualKeyCode=13, nativeVirtualKeyCode=13, text="\r" if t == "keyDown" else "")
    def reload(self):
        self.call("Page.navigate", url="file:///C:/Program%20Files/Bridge/resources/app.asar/app/app.html#/"); time.sleep(8)
    def to_collection(self):
        self.reload()
        self.click(36, 144); time.sleep(2)      # the globe: collections
        self.click(140, 68); time.sleep(4)      # Environment
        self.click(900, 650); time.sleep(0.5)
        assert self.click_text(r'^historic$'); time.sleep(4)
        assert self.click_text(r'^medieval village$'); time.sleep(5)
    def card(self, asset_id):
        return self.js("""(() => { for (const e of document.querySelectorAll('*')) { const bg=getComputedStyle(e).backgroundImage; if (bg && bg.includes('/%s/')) { e.scrollIntoView({block:'center'}); const b=e.getBoundingClientRect(); return [b.x+b.width/2,b.y+b.height/2,e.className.slice(0,40)]; } } return null; })()""" % asset_id)
    def open_asset(self, asset_id, tries=14):
        for _ in range(tries):
            card = self.card(asset_id)
            if card: time.sleep(0.5); card = self.card(asset_id); self.click(card[0], card[1]); time.sleep(3); return True
            self.js("[...document.querySelectorAll('*')].forEach(e=>{ if(e.scrollHeight>e.clientHeight+50 && getComputedStyle(e).overflowY!='visible') e.scrollTop=e.scrollTop+1800; })"); time.sleep(1.5)
        return False
    def title(self):
        return self.js("(() => { const h=[...document.querySelectorAll('*')].filter(e=>e.children.length==0 && e.innerText && /^(DOWNLOAD|DOWNLOADED|PURCHASED)$/i.test(e.innerText.trim())); return document.body.innerText.slice(0,0); })()")
