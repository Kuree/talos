// RUN: talos -emit-talos %s 2>/dev/null | FileCheck %s --check-prefix=SLANG
// RUN: talos -emit-talos %s 2>/dev/null | FileCheck %s --check-prefix=TALOS

`timescale 1ns / 1ps
module primitive_import(input wire a, b, control,
                        output wire gate_out, tri_out,
                        delayed_out, strength_out);
  and (gate_out, a, b);
  bufif0 (tri_out, a, control);
  bufif0 #5 (delayed_out, a, control);
  bufif0 (strong1, pull0) (strength_out, a, control);
endmodule

// SLANG-DAG: talos.sv.symbol.primitive_instance @{{[^ ]+}} <{{.*}}primitive_name = "and"{{.*}}time_precision_fs = 1000 : i64{{.*}}time_unit_fs = 1000000 : i64
// SLANG-DAG: talos.sv.symbol.primitive_instance @{{[^ ]+}} <{{.*}}primitive_name = "bufif0"{{.*}}time_precision_fs = 1000 : i64{{.*}}time_unit_fs = 1000000 : i64
// TALOS-DAG: talos.sv.symbol.primitive_instance @{{[^ ]+}} <{{.*}}primitive_name = "and"{{.*}}time_precision_fs = 1000 : i64{{.*}}time_unit_fs = 1000000 : i64
// TALOS-DAG: talos.sv.symbol.primitive_instance @{{[^ ]+}} <{{.*}}primitive_name = "bufif0"{{.*}}time_precision_fs = 1000 : i64{{.*}}time_unit_fs = 1000000 : i64
// SLANG-DAG: talos.sv.symbol.primitive_instance @{{[^ ]+}} <{{.*}}delay_fs = array<i64: 5000000>{{.*}}primitive_name = "bufif0"
// SLANG-DAG: talos.sv.symbol.primitive_instance @{{[^ ]+}} <{{.*}}drive_strength0 = 2 : i32{{.*}}drive_strength1 = 1 : i32{{.*}}primitive_name = "bufif0"
// TALOS-DAG: talos.sv.symbol.primitive_instance @{{[^ ]+}} <{{.*}}delay_fs = array<i64: 5000000>{{.*}}primitive_name = "bufif0"
// TALOS-DAG: talos.sv.symbol.primitive_instance @{{[^ ]+}} <{{.*}}drive_strength0 = 2 : i32{{.*}}drive_strength1 = 1 : i32{{.*}}primitive_name = "bufif0"
// SLANG-DAG: talos.sv.symbol.instance_body @{{[^ ]+}} <{{.*}}time_precision_fs = 1000 : i64{{.*}}time_unit_fs = 1000000 : i64
// TALOS-DAG: talos.sv.symbol.instance_body @{{[^ ]+}} <{{.*}}time_precision_fs = 1000 : i64{{.*}}time_unit_fs = 1000000 : i64
