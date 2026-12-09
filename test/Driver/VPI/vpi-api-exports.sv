// REQUIRES: native-elf
// A VPI library loaded at run time binds its routines from the simulator, so a
// --vpi=full executable defines and exports every runtime entry point, also
// one whose object file nothing else in the image references.
// RUN: talos --vpi=full %s -o %t
// RUN: llvm-readelf --dyn-syms %t | FileCheck %s

module vpi_api_exports;
  initial $display("run");
endmodule

// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_chk_error{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_compare_objects{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_control{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_flush{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_free_object{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_get{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_get64{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_get_cb_info{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_get_data{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_get_delays{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_get_str{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_get_systf_info{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_get_time{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_get_userdata{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_get_value{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_get_value_array{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_get_vlog_info{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_handle{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_handle_by_index{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_handle_by_multi_index{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_handle_by_name{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_handle_multi{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_iterate{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_mcd_close{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_mcd_flush{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_mcd_name{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_mcd_open{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_mcd_printf{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_mcd_vprintf{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_printf{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_put_delays{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_put_userdata{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_put_value{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_put_value_array{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_register_cb{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_register_systf{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_release_handle{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_remove_cb{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_scan{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}vpi_vprintf{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}tf_dofinish{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}tf_dostop{{$}}
// CHECK-DAG: {{FUNC +GLOBAL +DEFAULT +[0-9]+ }}talos_rt_v1_vpi_object_model{{$}}
