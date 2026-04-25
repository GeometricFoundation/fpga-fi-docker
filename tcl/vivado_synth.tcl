set PROJECT_NAME "fi_campaign"; set TOP_MODULE "fi_top"; set DEVICE "xc7z020clg484-1"
set DESIGN_DIR "/workspace/designs"; set RESULTS_DIR "/workspace/results"
create_project $PROJECT_NAME $RESULTS_DIR/vivado_project -part $DEVICE -force
add_files [glob $DESIGN_DIR/*.v]; add_files [glob $FPGA_FI_HOME/src/injector/*.v]
set_property top $TOP_MODULE [current_fileset]
synth_design -top $TOP_MODULE -part $DEVICE
opt_design; place_design; route_design
write_bitstream -force $RESULTS_DIR/${PROJECT_NAME}.bit
