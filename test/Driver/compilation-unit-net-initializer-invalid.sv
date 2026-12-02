// RUN: %split-file %s %t
// RUN: not talos --std=1800-2023 --top=top --vpi=off -emit-slang %t/invalid.sv -o /dev/null 2>&1 | FileCheck %s
// RUN: not talos --std=1800-2023 --top=top --vpi=full -emit-sim %t/invalid.sv -o /dev/null 2>&1 | FileCheck %s
// RUN: talos --std=1800-2023 --top=top --vpi=full -emit-sim %t/valid.sv -o /dev/null

// CHECK: invalid.sv":1:10): error: net declarations in compilation-unit scope cannot have assignments

//--- invalid.sv
wire n = 1'b1;
module top;
endmodule

//--- valid.sv
wire n;
logic value = 1'b1;
module top;
  wire internal_n = value;
  assign n = internal_n;
endmodule
