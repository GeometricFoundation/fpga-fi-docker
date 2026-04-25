#!/usr/bin/env python3
"""FPGA FI Report Generator"""
import argparse,json,os,sys
from datetime import datetime,timezone;from pathlib import Path
R=os.environ.get("FPGA_FI_RESULTS","/workspace/results")
def html(c):
    def rows(d): return "\n".join(f'<tr><td>{k.replace("_"," ").title()}</td><td style="font-family:monospace">{v}</td></tr>' for k,v in d.items() if k!="faults")
    return f"""<!DOCTYPE html><html><head><meta charset="UTF-8"><title>FI Report</title><style>*{{margin:0;padding:0}}body{{background:#09090b;color:#e4e4e7;font-family:system-ui;max-width:900px;margin:auto;padding:24px}}h1{{color:#fafafa;font-size:1.3rem}}h2{{color:#a1a1aa;margin:20px 0 8px;border-bottom:1px solid #27272a}}table{{width:100%;border-collapse:collapse;font-size:.8rem;margin:8px 0}}th{{text-align:left;color:#a1a1aa;padding:8px;border-bottom:1px solid #27272a}}td{{padding:8px;border-bottom:1px solid #1c1c1e}}</style></head><body><h1>FPGA FI Campaign Report</h1><p style="color:#71717a;font-size:.8rem">{datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M UTC")} · {c.get("campaign_id","?")}</p><h2>Config</h2><table>{rows(c.get("configuration",{}))}</table><h2>Synthesis</h2><table>{rows(c.get("synthesis",{}))}</table><h2>Injection</h2><table>{rows({k:v for k,v in c.get("injection",{}).items() if k!="faults"})}</table><h2>Analysis</h2><table>{rows(c.get("analysis",{}))}</table></body></html>"""
def main():
    p=argparse.ArgumentParser();p.add_argument("--results-dir",default=R);p.add_argument("--format",choices=["json","html","both"],default="html");a=p.parse_args()
    rd=Path(a.results_dir);cs=[]
    for f in sorted(rd.glob("campaign_*.json")):
        try: cs.append(json.load(open(f)))
        except: pass
    if not cs: print("No results."); return 1
    c=cs[-1];cid=c.get("campaign_id","latest")
    if a.format in("html","both"): (rd/f"report_{cid}.html").write_text(html(c)); print(f"HTML → {rd}/report_{cid}.html")
    if a.format in("json","both"): json.dump(c,open(rd/f"report_{cid}.json","w"),indent=2,default=str); print(f"JSON → {rd}/report_{cid}.json")
    return 0
if __name__=="__main__": sys.exit(main())
