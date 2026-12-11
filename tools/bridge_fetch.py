# Fetch purchased Megascans assets using the signed URLs Bridge itself logged
# (fallback for when Bridge's own downloader stalls at 0 bytes).
import re,os,sys,urllib.request
LOG=os.path.expandvars(r'%APPDATA%\Bridge\bridge.log')
LIB=os.path.expanduser(r'~\Documents\Megascans Library\Downloaded\3d')
txt=open(LOG,encoding='utf8',errors='replace').read()
def urls(i):
    d={}
    for m in re.finditer(r'https://(?:cdn-assets\.quixel\.com/%s|quixel-megascans-assets-payloads\.s3\.us-west-2\.amazonaws\.com)/(%s[^?"\\]*)\?([^"\\)\s]*)'%(i,i),txt):
        d[m.group(1)]=m.group(0)
    return d
want=re.compile(r'(\.json|_LOD0\.fbx|_2K_Albedo\.jpg|_2K_Roughness\.jpg|_2K_Normal_LOD0\.jpg|_2K_Displacement\.jpg|_Preview\.png|_Thumb_HighPoly\.png)$')
for i in sys.argv[2:]:
    out=os.path.join(LIB,sys.argv[1]+'_'+i); os.makedirs(out,exist_ok=True)
    u=urls(i)
    for name,url in sorted(u.items()):
        if not want.search(name): continue
        dst=os.path.join(out,name)
        if os.path.exists(dst) and os.path.getsize(dst)>0: continue
        try:
            urllib.request.urlretrieve(url,dst); print(i,name,os.path.getsize(dst))
        except Exception as e: print(i,name,'ERR',e)
