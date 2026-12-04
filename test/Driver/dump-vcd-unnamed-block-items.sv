// RUN: rm -rf %t && mkdir -p %t && cd %t
// RUN: talos --vpi=off -O0 %s -o %t/u.sim
// RUN: %t/u.sim
// RUN: FileCheck %s --implicit-check-not='$shadow' < %t/u.vcd

// IEEE 1800-2023 9.3.4: the items of an unnamed block cannot be referenced
// hierarchically, and the x of the unnamed begin shadows the module's x. A
// design image without VPI has no block statements to reach that x through,
// so it leaves the name top.x to the module variable. Both are dumped under
// their authored names.

// CHECK: $scope module top $end
// CHECK-DAG: $var {{[a-z]+}} 32 {{.*}} x [31:0] $end
// CHECK-DAG: $var {{[a-z]+}} 32 {{.*}} x [31:0] $end
// CHECK-DAG: $var {{[a-z]+}} 32 {{.*}} y [31:0] $end
// CHECK: $upscope $end
module top;
  int x = 1;
  initial begin
    int x;
    x = 2;
  end
  initial fork
    int y;
  join
  initial begin
    $dumpfile("u.vcd");
    $dumpvars(1, top);
  end
endmodule
