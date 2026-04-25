#!/usr/bin/env bash
command -v yosys &>/dev/null && command -v python3 &>/dev/null && [ -f /opt/fpga-fi-framework/scripts/run_campaign.py ] && exit 0 || exit 1
