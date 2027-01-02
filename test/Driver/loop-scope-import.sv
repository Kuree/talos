// RUN: talos -emit-talos %s -o - | FileCheck %s --check-prefix=SLANG
// RUN: talos -emit-talos %s -o - | FileCheck %s --check-prefix=SEMANTIC
module top;
  int data[2];
  int k;
  initial begin
    sweep: for (int i = 0; i < 2; i++) data[i] = i;
    for (k = 0; k < 2; k++) data[k] = k;
    each: foreach (data[j]) data[j] = j;
  end
endmodule
// SLANG: talos.sv.statement.block <{{.*}}is_implicit_loop_scope
// SLANG: talos.sv.statement.for_loop <{{.*}}has_local_variables = true
// SLANG: talos.sv.statement.for_loop <{has_condition = true, initializer_count = 1 : i64
// SLANG: talos.sv.statement.block <{{.*}}is_implicit_loop_scope
// SLANG: talos.sv.statement.foreach_loop
// SEMANTIC: talos.sv.statement.block <{{.*}}is_implicit_loop_scope
// SEMANTIC: talos.sv.statement.for_loop <{{.*}}has_local_variables = true
// SEMANTIC: talos.sv.statement.for_loop <{has_condition = true, initializer_count = 1 : i64
// SEMANTIC: talos.sv.statement.block <{{.*}}is_implicit_loop_scope
// SEMANTIC: talos.sv.statement.foreach_loop
