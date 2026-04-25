#!/usr/bin/env python3
"""FPGA FI Smoke Test"""
import argparse,json,os,subprocess,sys,time
from pathlib import Path
R=os.environ.get("FPGA_FI_RESULTS","/workspace/results")
G="\033[0;32m";X="\033[0;31m";C="\033[0;36m";N="\033[0m"
def chk(n,c):
    try: v=subprocess.run([c,"--version"],capture_output=True,text=True,timeout=10); print(f"  {G}✓{N} {n}: {v.stdout.strip().split(chr(10))[0]}"); return True
    except: print(f"  {X}✗{N} {n}"); return False
def main():
    print(f"\n{C}╔══════════════════════════════════════╗\n║   FPGA FI Smoke Test                  ║\n╚══════════════════════════════════════╝{N}\n")
    print(f"{C}[1/4] Tools...{N}"); t=chk("Yosys","yosys")&chk("GHDL","ghdl")&chk("Python3","python3")
    print(f"\n{C}[2/4] Python...{N}"); p=all(__import__(m,fromlist=[m]) or True for m in ["jinja2","numpy","matplotlib","flask","rich"])
    print(f"\n{C}[3/4] Yosys synth...{N}")
    try: d=Path("/tmp/fi_st");d.mkdir(exist_ok=True);(d/"t.v").write_text("module inv(input a,output y);assign y=~a;endmodule");s=subprocess.run(["yosys","-p","read_verilog /tmp/fi_st/t.v; synth_ice40 -top inv"],capture_output=True,timeout=60);print(f"  {G if s.returncode==0 else X}{'✓' if s.returncode==0 else '✗'}{N} Synthesis");sy=s.returncode==0
    except: print(f"  {X}✗{N} Error"); sy=False
    print(f"\n{C}[4/4] Quick FI...{N}")
    try: sys.path.insert(0,os.path.dirname(__file__));from run_campaign import FICampaign;c=FICampaign(num_faults=100,seed=42,output_dir=R);r=c.run();print(f"  {G}✓{N} {r['injection']['detection_rate_pct']:.2f}%");ok=True
    except Exception as e: print(f"  {X}✗{N} {e}");ok=False
    all_ok=t and p and sy and ok; print(f"\n{G if all_ok else X}{'✓ ALL PASS' if all_ok else '✗ SOME FAILED'}{N}\n")
    Path(R).mkdir(parents=True,exist_ok=True);json.dump({"overall":"PASS" if all_ok else "FAIL"},open(f"{R}/smoke_test_results.json","w"))
    return 0 if all_ok else 1
if __name__=="__main__": sys.exit(main())
