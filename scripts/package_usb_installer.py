#!/usr/bin/env python3
"""Create a USB recovery package from ESP-IDF's generated flash manifest."""
import argparse, csv, hashlib, json, shutil, zipfile
from datetime import datetime, timezone
from pathlib import Path
EXPECTED={"nvs":("data","nvs",0x9000,0x4000),"otadata":("data","ota",0xD000,0x2000),"phy_init":("data","phy",0xF000,0x1000),"ota_0":("app","ota_0",0x20000,0x3F0000),"ota_1":("app","ota_1",0x410000,0x3F0000),"assets":("data","spiffs",0x800000,0x800000)}
ALLOWED={0,0x8000,0xD000,0xF000,0x20000,0x800000}; REQUIRED={0,0x8000,0xD000,0x20000,0x800000}
def digest(path):
 h=hashlib.sha256()
 with path.open("rb") as f:
  for b in iter(lambda:f.read(1048576),b""): h.update(b)
 return h.hexdigest()
def read_partitions(path):
 rows={}; cursor=0
 with path.open(newline="",encoding="utf-8") as f:
  for row in csv.reader(f):
   if not row or row[0].strip().startswith("#"): continue
   row=[x.strip() for x in row]
   if len(row)<5: raise SystemExit(f"Malformed partition row: {row}")
   name,kind,subtype,off_text,size_text=row[:5]
   off=int(off_text,0) if off_text else cursor
   size=int(size_text[:-1])*1048576 if size_text.lower().endswith("m") else int(size_text,0)
   rows[name]=(kind,subtype,off,size); cursor=off+size
 if rows!=EXPECTED: raise SystemExit("Partition CSV differs from reviewed 16 MB layout; refusing USB package.\nExpected: "+repr(EXPECTED)+"\nActual: "+repr(rows))
 return rows
def main():
 p=argparse.ArgumentParser()
 p.add_argument("--build-dir",required=True,type=Path); p.add_argument("--partition-csv",required=True,type=Path)
 p.add_argument("--version",required=True); p.add_argument("--source-commit",required=True); p.add_argument("--upstream-commit",required=True)
 p.add_argument("--output-dir",required=True,type=Path); a=p.parse_args()
 build=a.build_dir.resolve(); out=a.output_dir.resolve(); flasher_path=build/"flasher_args.json"
 if not flasher_path.is_file(): raise SystemExit(f"Missing ESP-IDF manifest: {flasher_path}")
 parts=read_partitions(a.partition_csv.resolve()); flasher=json.loads(flasher_path.read_text(encoding="utf-8"))
 flash_files=flasher.get("flash_files"); args=flasher.get("write_flash_args") or []
 settings=flasher.get("flash_settings") or {}
 if not isinstance(flash_files,dict) or not flash_files: raise SystemExit("Unsupported flasher_args.json: flash_files missing")
 if not isinstance(args,list): raise SystemExit("Unsupported write_flash_args")
 write_args=[]; i=0
 while i<len(args):
  opt=str(args[i]).replace("_","-")
  if opt in ("--flash-mode","--flash-freq","--flash-size"):
   if i+1>=len(args): raise SystemExit(f"Missing value for {opt}")
   write_args.extend([opt,str(args[i+1])]); i+=2
  else: i+=1
 if not write_args:
  for key,opt in (("flash_mode","--flash-mode"),("flash_freq","--flash-freq"),("flash_size","--flash-size")):
   value=settings.get(key)
   if value: write_args.extend([opt,str(value)])
 flash_size=(settings.get("flash_size") or (write_args[write_args.index("--flash-size")+1] if "--flash-size" in write_args else "")).upper()
 if flash_size not in ("16MB","16M"):
  raise SystemExit("Build is not configured for 16 MB flash; flasher keys="+repr(sorted(flasher.keys()))+"; flash_settings="+repr(settings)+"; write_flash_args="+repr(args))
 if out.exists(): shutil.rmtree(out)
 payload=out/"payload"; payload.mkdir(parents=True); entries=[]; seen=set()
 nvs_start,nvs_size=parts["nvs"][2],parts["nvs"][3]
 for off_text,src_text in flash_files.items():
  off=int(str(off_text),0); src=Path(str(src_text)); src=(src if src.is_absolute() else build/src).resolve()
  if not src.is_file() or not src.stat().st_size: raise SystemExit(f"Missing/empty flash image {off_text}: {src}")
  size=src.stat().st_size
  if off in seen: raise SystemExit(f"Duplicate flash offset {off_text}")
  seen.add(off)
  if off==nvs_start: continue
  if off<nvs_start+nvs_size and off+size>nvs_start: raise SystemExit(f"Image overlaps NVS: {src.name}")
  if off not in ALLOWED: raise SystemExit(f"Unknown flash offset {off:#x}; refusing to guess")
  if off==0x20000: label="ota_0"; capacity=parts["ota_0"][3]
  elif off==0x800000: label="assets"; capacity=parts["assets"][3]
  elif off==0: label="bootloader"; capacity=0x8000
  elif off==0x8000: label="partition_table"; capacity=0x1000
  elif off==0xD000: label="otadata"; capacity=parts["otadata"][3]
  else: label="phy_init"; capacity=parts["phy_init"][3]
  if size>capacity: raise SystemExit(f"{label} image exceeds capacity")
  name=f"{off:08x}_{label}_{src.name}"; dest=payload/name; shutil.copy2(src,dest)
  entries.append({"partition":label,"offset":f"0x{off:06x}","file":f"payload/{name}","size":size,"sha256":digest(dest)})
 if not REQUIRED.issubset(seen): raise SystemExit("Missing required recovery segments: "+repr(sorted(REQUIRED-seen)))
 entries.sort(key=lambda x:int(x["offset"],0))
 manifest={"format":"ChatAI-TPIOS-USB-Installer-v1","product":"ChatAI TPIOS","target":"esp32s3","flash_size":"16MB","psram":"8MB","firmware_version":str(a.version),"source_commit":a.source_commit,"upstream_xiaozhi_commit":a.upstream_commit,"flash_write_args":write_args,"esptool_before":(flasher.get("extra_esptool_args") or {}).get("before","default_reset"),"esptool_after":(flasher.get("extra_esptool_args") or {}).get("after","hard_reset"),"esptool_stub":(flasher.get("extra_esptool_args") or {}).get("stub",True),"partition_table":"Exact XiaoZhi v2 16 MB CSV validated by packager","esp_idf_version":"v6.1","build_timestamp_utc":datetime.now(timezone.utc).isoformat(),"nvs_policy":"NVS at 0x9000 (0x4000 bytes) deliberately excluded and must remain untouched","ota_data_policy":"otadata is reinitialized so recovered ota_0 is selected","flash_files":entries}
 (out/"manifest.json").write_text(json.dumps(manifest,indent=2)+"\n",encoding="utf-8")
 here=Path(__file__).resolve().parent
 shutil.copy2(here/"install_usb.py",out/"install_usb.py"); shutil.copy2(here/"USB_INSTALL_README.md",out/"README_USB.md")
 archive=out.parent/f"ChatAI-TPIOS-USB-Installer-v{a.version}.zip"
 with zipfile.ZipFile(archive,"w",compression=zipfile.ZIP_STORED) as z:
  for f in sorted(out.rglob("*")):
   if f.is_file(): z.write(f,f.relative_to(out))
 with zipfile.ZipFile(archive) as z:
  bad=z.testzip()
  if bad: raise SystemExit(f"ZIP integrity error: {bad}")
  names=set(z.namelist())
  required_files={"install_usb.py","manifest.json","README_USB.md"}
  if not required_files.issubset(names):
   raise SystemExit("USB ZIP is incomplete; missing installer files: "+repr(sorted(required_files-names)))
  if any(name.lower().endswith(".zip") for name in names):
   raise SystemExit("Nested ZIP detected in USB installer; refusing to publish")
  archived_manifest=json.loads(z.read("manifest.json"))
  archived_parts={item["partition"] for item in archived_manifest.get("flash_files",[])}
  required_parts={"bootloader","partition_table","otadata","ota_0","assets"}
  if not required_parts.issubset(archived_parts):
   raise SystemExit("USB ZIP is missing required BIN payloads: "+repr(sorted(required_parts-archived_parts)))
  for item in archived_manifest["flash_files"]:
   if item["file"] not in names:
    raise SystemExit("Manifest payload missing from ZIP: "+item["file"])
 print(f"USB installer: {archive}"); print(f"Flash segments: {len(entries)}; bootloader, partition table, otadata, ota_0 and assets required; PHY init included only when ESP-IDF emits it; NVS excluded"); print(f"Archive SHA-256: {digest(archive)}")
if __name__=="__main__": main()
