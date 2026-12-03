// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim %S/Inputs/compilation-unit-directives-other.sv %s -o %t.read.mlir
// RUN: env TALOS_TEST_INPUT=%t.read.mlir TALOS_TEST_VPI=read %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.CompilationUnitDirectives
// RUN: talos --std=1800-2023 --top=top --single-unit --vpi=full -O3 -emit-sim %S/Inputs/compilation-unit-directives-other.sv %s -o %t.full.mlir
// RUN: env TALOS_TEST_INPUT=%t.full.mlir TALOS_TEST_VPI=full %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.CompilationUnitDirectives

package file_start;
  int value;
endpackage

`default_nettype tri0
`unconnected_drive pull1
module pull_up #(parameter int WIDTH = 1)(input wire [WIDTH-1:0] pin);
endmodule

`default_nettype none
`unconnected_drive pull0
package explicit_only;
  int value;
endpackage
interface down_if(input wire pin);
endinterface
program down_program(input wire pin);
endprogram

`nounconnected_drive
module no_drive(input wire pin);
endmodule

`resetall
module top;
  first_definition first(.pin());
  pull_up up_a(.pin());
  pull_up #(2) up_b(.pin());
  down_if io(.pin());
  down_program p(.pin());
  no_drive no(.pin());
endmodule
