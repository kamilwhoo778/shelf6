import os,sys,json,zipfile as z
from pathlib import Path
ID='PPSA98476'
def meta(data):
 p=json.loads(data);p.update(titleId=ID,conceptId=ID[4:],contentId='UP9000-'+ID+'_00-SHELFSTANDALONE1')
 for lang in p['localizedParameters'].values():
  if isinstance(lang,dict):lang['titleName']='Shelf 6'
 assert len(p['contentId'])==36
 return (json.dumps(p,indent=2)+'\n').encode()
def ui(s):
 old=len(s)
 hint=b'Or add Debrid Manager to Payload Manager and let it load the service at start. Its source is raw.githubusercontent.com/johninnl-mirror/debrid-manager/main/payloads.json'
 for a,b in [(hint,b'Use the service included with Shelf 6. Do not install the Debrid Manager service in its place.'),(b'Debrid M',b'Shelf6 M'),(b'/data/debrid-manager-title',b'/data/shelf6-manager-title'),(b'Unpack ZIP and RAR archives',b'Unpack ZIP, RAR and 7z')]:
  assert a in s and len(b)<=len(a)
  s=s.replace(a,b.ljust(len(a)))
 assert old==len(s) and b'Debrid Manager' not in s
 return s
with z.ZipFile(sys.argv[1]) as src,z.ZipFile(sys.argv[2],'w',z.ZIP_DEFLATED) as out:
 for f in src.infolist():
  n=f.filename
  if not n.startswith('PPSA83626/') or '/music/' in n or n.endswith(('.at9','Shelf-6.txt')):continue
  name=n[10:]
  if name in ['assets/debrid-manager.elf','assets/pkg-installer.elf']:data=Path('build',Path(name).name).read_bytes()
  elif name=='sce_sys/param.json':data=meta(src.read(f));Path('title/ps5/sce_sys/param.json').write_bytes(data)
  elif name=='sce_sys/icon0.png':data=Path('shelf-icon.png').read_bytes();Path('title/ps5/sce_sys/icon0.png').write_bytes(data)
  elif name=='eboot.bin':data=ui(src.read(f))
  elif name=='assets/dm/release-notes.txt':data=Path('SHELF.txt').read_bytes()
  else:data=src.read(f)
  f.filename=ID+'/'+name;out.writestr(f,data)
 out.write('SHELF.txt',ID+'/SHELF.txt')
with z.ZipFile(sys.argv[2]) as app:
 assert app.testzip() is None
 assert all(n.startswith(ID+'/') for n in app.namelist())
 assert json.loads(app.read(ID+'/sce_sys/param.json'))['titleId']==ID
 assert b'Shelf6 Manager' in app.read(ID+'/eboot.bin')
 for n in ('debrid-manager.elf','pkg-installer.elf'):
  assert app.read(ID+'/assets/'+n)==Path('build',n).read_bytes()
 print(len(app.namelist()),'entries checked')
