#!/usr/bin/env bash
set -euo pipefail
G='\033[0;32m' R='\033[0;31m' A='\033[0;33m' B='\033[0;34m' C='\033[0;36m' N='\033[0m'
echo -e "${C}╔══════════════════════════════════════════════════════════════╗"
echo -e "║   Reproducible FPGA Fault Injection Framework v2.4.1        ║"
echo -e "║   Dockerized One-Click Environment                          ║"
echo -e "╚══════════════════════════════════════════════════════════════╝${N}"
echo -e "${B}[1/4] Verifying FPGA toolchain...${N}"
for t in "Yosys:yosys" "GHDL:ghdl" "nextpnr:nextpnr-ice40" "icepack:icepack" "Python3:python3" "OpenOCD:openocd"; do
  n=${t%:*}; c=${t#*:}; if command -v "$c" &>/dev/null; then echo -e "  ${G}✓${N} $n: $($c --version 2>/dev/null | head -1)"; else echo -e "  ${R}✗${N} $n: NOT FOUND"; fi
done
echo -e "${B}[2/4] Detecting vendor tools...${N}"
[ -x "${XILINX_VIVADO:-/opt/xilinx/Vivado}/bin/vivado" ] 2>/dev/null && echo -e "  ${G}✓${N} Vivado mounted" || echo -e "  ${A}⚠${N} Vivado: not mounted"
[ -x "${INTEL_QUARTUS:-/opt/intel/quartus}/bin/quartus" ] 2>/dev/null && echo -e "  ${G}✓${N} Quartus mounted" || echo -e "  ${A}⚠${N} Quartus: not mounted"
echo -e "${B}[3/4] Python deps...${N}"
for p in jinja2 numpy matplotlib flask rich; do python3 -c "import $p" 2>/dev/null && echo -e "  ${G}✓${N} $p" || echo -e "  ${R}✗${N} $p"; done
echo -e "${B}[4/4] Workspace...${N}"; mkdir -p "${FPGA_FI_RESULTS:-/workspace/results}" "${FPGA_FI_DESIGNS:-/workspace/designs}"
echo -e "${G}Ready for fault injection!${N}"
case "$1" in --help|-h) echo "Usage: docker run fpga-fi-framework [--smoke-test|--campaign|--dashboard|--validate|--shell|--version]";; --smoke-test) exec python3 /opt/fpga-fi-framework/scripts/smoke_test.py --num-faults 100 --quick;; --campaign) shift; exec python3 /opt/fpga-fi-framework/scripts/run_campaign.py "$@";; --dashboard) shift; exec python3 /opt/fpga-fi-framework/scripts/dashboard_server.py --host 0.0.0.0 --port 8080 "$@";; --validate) shift; exec python3 /opt/fpga-fi-framework/scripts/validate_results.py "$@";; --shell) exec /bin/bash;; --version) echo "v2.4.1";; *) exec "$@";; esac
