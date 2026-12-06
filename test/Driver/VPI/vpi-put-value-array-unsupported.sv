// REQUIRES: native-elf
// RUN: timeout 60 %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-put-value-array-unsupported.c -I%resource_dir/include -o %t.so
// RUN: timeout 600 talos --vpi=full %s %t.so -o %t.exe
// RUN: timeout 60 %t.exe | FileCheck %s

// CHECK: VPI bulk array puts are not supported
// CHECK-NEXT: array=1,2,3

module top;
  int elems [0:2] = '{1, 2, 3};
  import "DPI-C" context function int replace_slice();

  initial begin
    #1;
    if (!replace_slice()) $fatal(1, "expected a VPI array put error");
    #1;
    $display("array=%0d,%0d,%0d", elems[0], elems[1], elems[2]);
    $finish;
  end
endmodule
