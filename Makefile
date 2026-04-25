.DEFAULT_GOAL := help
IMAGE := fpga-fi-framework
TAG := latest
RESULTS := ./results

build: ## Build Docker image
    docker build -t $(IMAGE):$(TAG) .

smoke-test: build ## Quick 100-fault test (~1 min)
    docker run --rm -v $(RESULTS):/workspace/results $(IMAGE):$(TAG) --smoke-test

quick-demo: build ## 1000-fault demo (~3 min)
    docker run --rm -v $(RESULTS):/workspace/results $(IMAGE):$(TAG) --campaign --fault-model seu --num-faults 1000

campaign-seu: build ## Full SEU campaign
    docker run --rm -v $(RESULTS):/workspace/results $(IMAGE):$(TAG) --campaign --fault-model seu --num-faults 10000

campaign-all: build ## All fault models
    docker run --rm -v $(RESULTS):/workspace/results $(IMAGE):$(TAG) --campaign --fault-model all --num-faults 10000

campaign-vivado: build ## With Vivado
    docker run --rm -v $(RESULTS):/workspace/results -v /opt/Xilinx/Vivado:/opt/xilinx/Vivado:ro $(IMAGE):$(TAG) --campaign --platform vivado-zynq

dashboard: build ## Start dashboard on :8080
    docker run --rm -d --name fi-dashboard -p 8080:8080 -v $(RESULTS):/workspace/results $(IMAGE):$(TAG) --dashboard
    @echo "→ http://localhost:8080"

dashboard-stop: ## Stop dashboard
    docker stop fi-dashboard 2>/dev/null; docker rm fi-dashboard 2>/dev/null

validate: build ## Validate results
    docker run --rm -v $(RESULTS):/workspace/results $(IMAGE):$(TAG) --validate

report: build ## Generate HTML report
    docker run --rm -v $(RESULTS):/workspace/results $(IMAGE):$(TAG) python3 /opt/fpga-fi-framework/scripts/generate_report.py --format html

shell: build ## Interactive shell
    docker run --rm -it -v $(RESULTS):/workspace/results $(IMAGE):$(TAG) --shell

compose-up: ## Start all services
    docker compose up -d

compose-down: ## Stop all services
    docker compose down

help: ## Show help
    @grep -E '^[a-zA-Z_-]+:.*?## ' $(MAKEFILE_LIST) | sort | awk 'BEGIN{FS=":.*?## "}{printf "\033[36m%-20s\033[0m %s\n",$$1,$$2}'
