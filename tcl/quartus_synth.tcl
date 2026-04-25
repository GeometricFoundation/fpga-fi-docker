set PROJECT_NAME "fi_campaign"; set TOP_MODULE "fi_top"; set DEVICE "5CSEMA5F31C6"
set DESIGN_DIR "/workspace/designs"; set RESULTS_DIR "/workspace/results"
project_new $PROJECT_NAME -overwrite
set_global_assignment -name DEVICE $DEVICE; set_global_assignment -name TOP_LEVEL_ENTITY $TOP_MODULE
foreach f [glob -nocomplain $DESIGN_DIR/*.v] { set_global_assignment -name VERILOG_FILE $f }
foreach f [glob -nocomplain $FPGA_FI_HOME/src/injector/*.v] { set_global_assignment -name VERILOG_FILE $f }
execute_flow -compile; project_close
