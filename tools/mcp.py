import sys,json
sys.path.insert(0,r'E:\CLAUDE PROJECTS\XSI_MCP')
import mcp_server
def t(_tool,**a):
    r=mcp_server.call_tool(_tool,a)
    return "\n".join(c.get("text","") for c in r.get("content",[]) if c.get("type")=="text")
if __name__=="__main__":
    print(t(sys.argv[1],**json.loads(sys.argv[2])))
