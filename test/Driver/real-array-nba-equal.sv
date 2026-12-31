// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// Compare at commit. An equal queue assignment still outdates a reference
// into the old value (7.10.3, 9.4.2, 10.4.2).
module top;
  real q[$] = {0.0};
  real a[int] = '{1: 0.0};
  real x = $bitstoreal(64'h7ff8000000000001);
  always @* if ($time) $display("%0t %h %h", $time, $realtobits(q[0]),
                                $realtobits(a[1]));
  task automatic hold(ref real item);
    #2 item = 1.0;
  endtask
  initial begin
    #1 q <= {x}; a <= '{1: x};
    #1 fork hold(q[0]); join_none
    #1 q <= q; a <= a;
    #2 $display("kept %h", $realtobits(q[0]));
    q <= #2 {x}; a <= #2 '{1: x};
    #1 q[0] = -0.0; a[1] = -0.0;
    #2 $display("done");
  end
endmodule

// CHECK: 1 7ff8000000000001 7ff8000000000001
// CHECK-NEXT: kept 7ff8000000000001
// CHECK-NEXT: 6 8000000000000000 8000000000000000
// CHECK-NEXT: 7 7ff8000000000001 7ff8000000000001
// CHECK-NEXT: done
