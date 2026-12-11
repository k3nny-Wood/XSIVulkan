# usage: python stepshot.py out_prefix frame [frame...]   (steps the timeline from 1, screenshots Softimage's window crop at each frame)
import sys,subprocess,os
sys.path.insert(0,r'E:\CLAUDE PROJECTS\XSI_MCP')
import mcp_server
from PIL import Image
import io,time
pre=sys.argv[1]; frames=[int(x) for x in sys.argv[2:]]
def run(code): return mcp_server.text_of(mcp_server.run_code(code,300))
run("Application.SetValue('PlayControl.Current',1)")
cur=1; ims=[]
for f in frames:
    run("import time\nfor k in range(%d,%d):\n    Application.SetValue('PlayControl.Current',k); Application.Desktop.RedrawUI(); time.sleep(0.1)\n"%(cur+1,f+1))
    cur=f; time.sleep(1.5)
    r=mcp_server.call("ping",timeout=5)
    png,note=mcp_server.capture_window(int(r["pid"]))
    im=Image.open(io.BytesIO(png)).crop((1000,250,2400,1050)); ims.append(im.resize((700,400)))
W=Image.new("RGB",(1400,400*((len(ims)+1)//2)))
for i,im in enumerate(ims): W.paste(im,((i%2)*700,(i//2)*400))
W.save(pre+".png")
