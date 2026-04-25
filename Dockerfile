FROM ubuntu:22.04 AS builder
ENV DEBIAN_FRONTEND=noninteractive TZ=UTC
RUN apt-get update && apt-get install -y --no-install-recommends build-essential cmake git pkg-config bison flex libreadline-dev gawk tcl-dev libffi-dev zlib1g-dev autoconf gperf && rm -rf /var/lib/apt/lists/*
RUN git clone --depth=1 --recursive https://github.com/YosysHQ/yosys.git /tmp/yosys && cd /tmp/yosys && make -j$(nproc) PREFIX=/opt/fpga-fi && make install PREFIX=/opt/fpga-fi && rm -rf /tmp/yosys
RUN git clone --depth=1 https://github.com/ghdl/ghdl.git /tmp/ghdl && cd /tmp/ghdl && mkdir build && cd build && cmake .. -DCMAKE_INSTALL_PREFIX=/opt/fpga-fi -DCMAKE_BUILD_TYPE=Release && cmake --build . -j$(nproc) && cmake --build . --target install && rm -rf /tmp/ghdl
RUN git clone --depth=1 https://github.com/YosysHQ/icestorm.git /tmp/icestorm && cd /tmp/icestorm && make -j$(nproc) PREFIX=/opt/fpga-fi && make install PREFIX=/opt/fpga-fi && rm -rf /tmp/icestorm
RUN git clone --depth=1 https://github.com/YosysHQ/nextpnr.git /tmp/nextpnr && cd /tmp/nextpnr && mkdir build && cd build && cmake .. -DCMAKE_INSTALL_PREFIX=/opt/fpga-fi -DCMAKE_BUILD_TYPE=Release -DARCH=ice40 && cmake --build . -j$(nproc) && cmake --build . --target install && rm -rf /tmp/nextpnr

FROM ubuntu:22.04 AS runtime
ENV DEBIAN_FRONTEND=noninteractive TZ=UTC
RUN apt-get update && apt-get install -y --no-install-recommends python3 python3-pip python3-venv tcl tcllib libreadline8 libffi8 zlib1g git curl wget jq make serialport-tools openocd && rm -rf /var/lib/apt/lists/*
COPY --from=builder /opt/fpga-fi /opt/fpga-fi
ENV PATH="/opt/fpga-fi/bin:${PATH}" LD_LIBRARY_PATH="/opt/fpga-fi/lib:${LD_LIBRARY_PATH}"
WORKDIR /opt/fpga-fi-framework
COPY requirements.txt .
RUN python3 -m pip install --no-cache-dir -r requirements.txt
COPY src/ ./src/ COPY scripts/ ./scripts/ COPY config/ ./config/ COPY tcl/ ./tcl/ COPY tests/ ./tests/
RUN chmod +x scripts/*.sh scripts/*.py && mkdir -p /workspace/results /workspace/designs
ENV FPGA_FI_HOME="/opt/fpga-fi-framework" FPGA_FI_RESULTS="/workspace/results" FPGA_FI_DESIGNS="/workspace/designs" FPGA_FI_CONFIG="/opt/fpga-fi-framework/config" XILINX_VIVADO="/opt/xilinx/Vivado" INTEL_QUARTUS="/opt/intel/quartus"
COPY docker-entrypoint.sh /usr/local/bin/ && chmod +x /usr/local/bin/docker-entrypoint.sh
HEALTHCHECK --interval=60s --timeout=15s --start-period=30s --retries=3 CMD /opt/fpga-fi-framework/scripts/healthcheck.sh || exit 1
EXPOSE 8080
VOLUME ["/workspace/results","/workspace/designs"]
ENTRYPOINT ["docker-entrypoint.sh"]
CMD ["--help"]
