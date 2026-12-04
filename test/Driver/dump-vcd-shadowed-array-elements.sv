// RUN: rm -rf %t && mkdir -p %t && cd %t
// RUN: talos --vpi=off -O0 %s -o %t/sim
// RUN: %t/sim
// RUN: FileCheck %s --implicit-check-not='$shadow' < %t/shadow-elements.vcd

// CHECK: $scope module top $end
// CHECK-DAG: $var reg 4 {{[^ ]+}} items [3:0] $end
// CHECK-DAG: $var reg 4 {{[^ ]+}} items[3] [3:0] $end
// CHECK-DAG: $var reg 4 {{[^ ]+}} items[2] [3:0] $end
// CHECK: $upscope $end

module top;
  logic [3:0] items = 1;
  initial begin
    logic [3:0] items [3:2];
    items[3] = 2;
    items[2] = 3;
  end
  initial begin
    $dumpfile("shadow-elements.vcd");
    $dumpvars(1, top);
    #1 $finish;
  end
endmodule
