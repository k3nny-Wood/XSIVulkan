import sys,os
sys.path.insert(0,r'E:\CLAUDE PROJECTS\XSI_MCP')
import mcp_server
r=mcp_server.call("ping",timeout=5)
png,note=mcp_server.capture_window(int(r["pid"]))
open(sys.argv[1],'wb').write(png) if png else print(note)
