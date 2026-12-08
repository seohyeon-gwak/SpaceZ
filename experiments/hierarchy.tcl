set_param general.maxThreads 1
open_checkpoint [lindex $argv 0]
report_utilization -hierarchical -hierarchical_depth 12 -file [lindex $argv 1]
close_design
