create_clock -name clk -period 10.000 [get_ports clk]
set_max_delay -from [get_pins -hierarchical *fi_injector*] -to [get_pins -hierarchical *fi_detector*] 5.0
set_false_path -from [get_ports fi_trigger*]
set_multicycle_path 2 -setup -from [get_pins -hierarchical *detection_reg*]
