import sys,time
sys.path.insert(0,'tools')
from bridge_nav import Bridge
JS="""(()=>{const t=%r;for(const e of document.querySelectorAll('*')){if(e.children.length==0&&e.innerText&&e.innerText.trim().toLowerCase()===t){e.scrollIntoView({block:'center'});const r=e.getBoundingClientRect();if(r.width>0)return [r.x+r.width/2,r.y+r.height/2]}}})()"""
def goto_medieval(b):
    b.click(36,144); time.sleep(2); b.click(140,68); time.sleep(2)
    for t in ('historic','medieval village'):
        p=b.js(JS%t); time.sleep(1); p=b.js(JS%t); b.click(*p); time.sleep(3)
