FROM ubuntu:24.04
RUN apt-get update \
 && apt-get install -y --no-install-recommends make iverilog yosys python3 python3-cryptography \
 && rm -rf /var/lib/apt/lists/*
WORKDIR /work
COPY . .
CMD ["make", "help"]
