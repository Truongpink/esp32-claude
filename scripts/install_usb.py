#!/usr/bin/env python3
"""Cross-platform installer; writes only manifest-listed ranges and never erases all flash."""
import argparse,hashlib,json,subprocess,sys
from pathlib import Path
NVS_START,NVS_END=0x9000,0xD000; REQUIRED={0,0x8000,0xD000,0xF000,0x20000,0x800000}
def digest(path):
 h=hashlib.sha256()
 with path.open("rb") as f:
  for b in iter(lambda:f.read(1048576),b""): h.update(b)
 return h.hexdigest()
def main():
 p=argparse.ArgumentParser(description="ChatAI TPIOS USB recovery installer")
 p.add_argument("--port",required=True,help="COM5 or /dev/ttyUSB0"); p.add_argument("--baud",type=int,default=460800); p.add_argument("--dry-run",action="store_true")
 a=p.parse_args(); root=Path(__file__).resolve().parent; m=json.loads((root/"manifest.json").read_text(encoding="utf-8"))
 if m.get("target")!="esp32s3" or m.get("flash_size")!="16MB": raise SystemExit("Wrong target or flash size")
 cmd=[sys.executable,"-m","esptool","--chip","esp32s3","--port",a.port,"--baud",str(a.baud),"--before",m.get("esptool_before","default_reset"),"--after",m.get("esptool_after","hard_reset")]
 if not m.get("esptool_stub",True): cmd.append("--no-stub")
 cmd.append("write-flash")
 cmd.extend(m.get("flash_write_args",[])); seen=set()
 for e in m.get("flash_files",[]):
  off=int(e["offset"],0); f=(root/e["file"]).resolve()
  if not f.is_file() or f.stat().st_size!=int(e["size"]): raise SystemExit(f"Missing/size mismatch: {f}")
  if digest(f)!=e["sha256"]: raise SystemExit(f"SHA-256 mismatch: {f}")
  if off<NVS_END and off+f.stat().st_size>NVS_START: raise SystemExit(f"Safety stop: {f.name} overlaps NVS")
  if off in seen: raise SystemExit(f"Duplicate offset: {e['offset']}")
  seen.add(off); cmd.extend([e["offset"],str(f)])
 if not REQUIRED.issubset(seen): raise SystemExit("Required flash segment missing")
 print("ChatAI TPIOS "+str(m.get("firmware_version"))+" | ESP32-S3 | 16 MB Flash")
 print("NVS 0x9000-0xCFFF: NOT WRITTEN"); print("otadata reset to select ota_0; ota_1 app image is not overwritten")
 print("No erase_flash command. Only listed flash ranges are written.")
 print("Command: "+" ".join('"'+x+'"' if " " in x else x for x in cmd))
 if a.dry_run: return 0
 if input("Put board in download mode. Type FLASH to continue: ").strip()!="FLASH": print("Cancelled; nothing written."); return 2
 result=subprocess.run(cmd,cwd=root)
 if result.returncode: raise SystemExit(result.returncode)
 print("esptool finished. Reboot and verify OLED, Wi-Fi/Web Admin and firmware version."); return 0
if __name__=="__main__": raise SystemExit(main())
