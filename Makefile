.DEFAULT_GOAL := help
PYTHON ?= python3
IMAGE := fpga-fi-sim

test: ## Run the tests (RTL checks need Icarus Verilog)
	$(PYTHON) -m unittest -v tests.test_framework

matrix: ## Exhaustive campaigns for every protection and fault model
	$(PYTHON) -m fi_sim matrix --out results/summary.json

cosim: ## Compare the Python model with the Verilog RTL
	$(PYTHON) -m fi_sim cosim --faults 2000

synth: ## Cell counts for iCE40, needs Yosys
	@for p in 0 1 2 3; do echo "PROT=$$p"; yosys -Q -q -p "read_verilog rtl/plic_ft.v; chparam -set PROT $$p plic_ft; synth_ice40 -flatten -top plic_ft; tee -a /dev/stdout stat"; done

opentitan: ## Campaigns on the OpenTitan RV_PLIC, needs Yosys and g++
	$(PYTHON) opentitan/build.py
	$(PYTHON) opentitan/run.py check
	$(PYTHON) opentitan/run.py campaign --expect opentitan/expected.json

docker: ## Build the image and run tests, co-simulation and campaigns
	docker build -t $(IMAGE) .
	docker run --rm $(IMAGE) make test cosim matrix

help: ## Show this help
	@grep -E '^[a-z-]+:.*?## ' $(MAKEFILE_LIST) | awk 'BEGIN{FS=":.*?## "}{printf "%-10s %s\n",$$1,$$2}'

.PHONY: test matrix cosim synth opentitan docker help
