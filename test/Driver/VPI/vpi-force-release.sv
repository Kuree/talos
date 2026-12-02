// REQUIRES: native-elf
// RUN: mkdir -p %t.dir/lib %t.dir/bin
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi_startup.c -I%resource_dir/include -Wl,-soname,libtalos_vpi_test.so -o %t.dir/lib/libtalos_vpi_test.so
// RUN: cd %t.dir && talos --vpi=full %s lib/libtalos_vpi_test.so -o bin/simulator
// RUN: %t.dir/bin/simulator | FileCheck %s

module vpi_top;
  import "DPI-C" function int vpi_release_value();
  import "DPI-C" function int vpi_release_net();
  import "DPI-C" function int vpi_force_release_value();
  logic [63:0] value;
  logic driver;
  wire net_value;
  assign net_value = driver;
  initial begin
    value = 64'hffff;
    driver = 0;
    #1;
    $display("run value=%0d", value);
    $display("forced net=%0d", net_value);
    $display("released value=%0d", vpi_release_value());
    $display("released net=%0d", vpi_release_net());
    value = 9;
    $display("after value=%0d", value);
    assign value = 11;
    $display("vpi assign restore=%0d", vpi_force_release_value());
    deassign value;
  end

  final $display("final marker");
endmodule

// Packed dimensions on bit/logic variables retain the vpiBitVar/vpiLogicVar
// kind, so both logic declarations remain visible through vpiReg.
// CHECK: traverse module=vpi_top scope=vpi_top regs=2 same=1
// CHECK-NEXT: startup vpi_top.value size=64 aval=ffffffff bval=ffffffff
// CHECK-NEXT: binary underscore=9
// CHECK-NEXT: run value=7
// CHECK-NEXT: forced net=1
// CHECK-NEXT: released value=7
// CHECK-NEXT: released net=0
// CHECK-NEXT: after value=9
// CHECK-NEXT: vpi assign restore=1311
// CHECK-NEXT: final marker
