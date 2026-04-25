#!/usr/bin/env python3
"""FPGA FI Test Suite"""
import json,os,sys,tempfile
import numpy as np; import pytest
sys.path.insert(0,os.path.join(os.path.dirname(__file__),"..","scripts"))
from run_campaign import FICampaign,SEUFaultModel,BitFlipFaultModel,TimingFaultModel
class TestModels:
    def test_seu(self): f=SEUFaultModel().generate_fault({"total_config_bits":10000},np.random.default_rng(42)); assert f["fault_type"]=="seu"
    def test_bitflip(self): f=BitFlipFaultModel().generate_fault({"total_config_bits":10000},np.random.default_rng(42)); assert f["fault_type"]=="bit-flip"
    def test_timing(self): f=TimingFaultModel().generate_fault({"total_config_bits":10000,"critical_paths":["p0"]},np.random.default_rng(42)); assert f["fault_type"]=="timing"
class TestCampaign:
    def test_run(self):
        with tempfile.TemporaryDirectory() as d: r=FICampaign(num_faults=100,seed=42,output_dir=d).run(); assert r["injection"]["total_faults"]==100
    def test_repro(self):
        with tempfile.TemporaryDirectory() as d1,d2: r1=FICampaign(num_faults=100,seed=42,output_dir=d1).run(); r2=FICampaign(num_faults=100,seed=42,output_dir=d2).run(); assert r1["injection"]["detection_rate_pct"]==r2["injection"]["detection_rate_pct"]
if __name__=="__main__": pytest.main([__file__,"-v"])
