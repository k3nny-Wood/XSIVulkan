import sys,json,base64
sys.path.insert(0,r'E:\CLAUDE PROJECTS\XSI_MCP')
import mcp_server
args=json.loads(sys.argv[2]) if len(sys.argv)>2 else {}
r=mcp_server.call_tool("xsi_render",args)
for c in r.get("content",[]):
    if c.get("type")=="image":
        open(sys.argv[1],"wb").write(base64.b64decode(c["data"])); print("saved")
    else: print(c.get("text"))
