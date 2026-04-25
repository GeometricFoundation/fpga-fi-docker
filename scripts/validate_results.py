#!/usr/bin/env python3
"""FPGA FI Result Validation"""
import argparse,json,os,sys
from pathlib import Path
R=os.environ.get("FPGA_FI_RESULTS","/workspace/results")
def main():
    p=argparse.ArgumentParser();p.add_argument("--results-dir",default=R);p.add_argument("--output",default=None);a=p.parse_args()
    cs=[];rd=Path(a.results_dir)
    for f in sorted(rd.glob("campaign_*.json")):
        try: cs.append(json.load(open(f)))
        except: pass
    if not cs: print("No results."); return 1
    vs=[];PASS=99.5;WARN=97.0
    for c in cs:
        r=c.get("injection",{}).get("detection_rate_pct",0);v="PASS" if r>=PASS else("WARN" if r>=WARN else "FAIL")
        icon={"PASS":"✓","WARN":"⚠","FAIL":"✗"}[v]
        print(f"  {icon} {c.get('campaign_id','?')}: {r:.2f}% [{v}]");vs.append(v)
    ov="FAIL" if "FAIL" in vs else("PASS" if all(v=="PASS" for v in vs) else "WARN")
    out=a.output or f"{a.results_dir}/validation_report.json"
    json.dump({"overall_verdict":ov,"campaigns":len(vs),"validations":[{"id":c.get("campaign_id"),"rate":c.get("injection",{}).get("detection_rate_pct",0),"verdict":v} for c,v in zip(cs,vs)]},open(out,"w"),indent=2)
    print(f"\nOverall: {ov} | Saved to {out}")
    return 0 if ov!="FAIL" else 1
if __name__=="__main__": sys.exit(main())
