// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 F.5.3.2: an attempt has failed once letters that satisfy every
// Boolean expression would not let it hold, and holds strongly once letters
// that satisfy none would. An operand that no letter can change therefore
// decides the attempt at 5, before the disable condition at 6.
// CHECK-NOT: {{pass|fail}}
// CHECK-DAG: {{^}}p_snext fail 5{{$}}
// CHECK-DAG: {{^}}p_next fail 5{{$}}
// CHECK-DAG: {{^}}p_next3 fail 5{{$}}
// CHECK-DAG: {{^}}p_alw fail 5{{$}}
// CHECK-DAG: {{^}}p_salw fail 5{{$}}
// CHECK-DAG: {{^}}p_sev fail 5{{$}}
// CHECK-DAG: {{^}}p_ev fail 5{{$}}
// CHECK-DAG: {{^}}p_until_l fail 5{{$}}
// CHECK-DAG: {{^}}p_suntil_r fail 5{{$}}
// CHECK-DAG: {{^}}p_suntil_with fail 5{{$}}
// CHECK-DAG: {{^}}p_until_with fail 5{{$}}
// CHECK-DAG: {{^}}p_neg fail 5{{$}}
// CHECK-DAG: {{^}}p_follow fail 5{{$}}
// CHECK-DAG: {{^}}p_accept fail 5{{$}}
// CHECK-DAG: {{^}}p_reject fail 5{{$}}
// CHECK-DAG: {{^}}p_both fail 5{{$}}
// CHECK-DAG: {{^}}p_ifelse fail 5{{$}}
// CHECK-DAG: {{^}}p_until_p pass 5{{$}}
// CHECK-DAG: {{^}}p_next_p pass 5{{$}}
// CHECK-NOT: {{pass|fail}}
// CHECK: end
module top;
  bit clk, a = 1, b = 1, c = 1, d, rst;
  always #5 clk = ~clk;
  default clocking @(posedge clk); endclocking
  sequence never; a intersect (b ##1 c); endsequence

  p_snext: assert property (disable iff (rst) a #-# s_nexttime strong(never))
    $display("p_snext pass %0t", $time); else $display("p_snext fail %0t", $time);
  p_next: assert property (disable iff (rst) a #-# nexttime weak(never))
    $display("p_next pass %0t", $time); else $display("p_next fail %0t", $time);
  p_next3: assert property (disable iff (rst) a #-# nexttime [3] strong(never))
    $display("p_next3 pass %0t", $time); else $display("p_next3 fail %0t", $time);
  p_alw: assert property (disable iff (rst) a |-> always strong(never))
    $display("p_alw pass %0t", $time); else $display("p_alw fail %0t", $time);
  p_salw: assert property (disable iff (rst) a |-> s_always [1:3] strong(never))
    $display("p_salw pass %0t", $time); else $display("p_salw fail %0t", $time);
  p_sev: assert property (disable iff (rst) a |-> s_eventually strong(never))
    $display("p_sev pass %0t", $time); else $display("p_sev fail %0t", $time);
  p_ev: assert property (disable iff (rst) a |-> eventually [1:3] weak(never))
    $display("p_ev pass %0t", $time); else $display("p_ev fail %0t", $time);
  p_until_l: assert property (disable iff (rst) a |-> (strong(never) until weak(never)))
    $display("p_until_l pass %0t", $time); else $display("p_until_l fail %0t", $time);
  p_suntil_r: assert property (disable iff (rst) a |-> (a s_until strong(never)))
    $display("p_suntil_r pass %0t", $time); else $display("p_suntil_r fail %0t", $time);
  p_suntil_with: assert property (disable iff (rst) a |-> (a s_until_with strong(never)))
    $display("p_suntil_with pass %0t", $time); else $display("p_suntil_with fail %0t", $time);
  p_until_with: assert property (disable iff (rst) a |-> (strong(never) until_with (nexttime a)))
    $display("p_until_with pass %0t", $time); else $display("p_until_with fail %0t", $time);
  p_neg: assert property (disable iff (rst) a #-# not (nexttime (not strong(never))))
    $display("p_neg pass %0t", $time); else $display("p_neg fail %0t", $time);
  p_follow: assert property (disable iff (rst) (a ##2 a) #-# strong(never))
    $display("p_follow pass %0t", $time); else $display("p_follow fail %0t", $time);
  p_accept: assert property (disable iff (rst) a |-> accept_on (d) (nexttime strong(never)))
    $display("p_accept pass %0t", $time); else $display("p_accept fail %0t", $time);
  p_reject: assert property (disable iff (rst) a |-> reject_on (d) (nexttime strong(never)))
    $display("p_reject pass %0t", $time); else $display("p_reject fail %0t", $time);
  p_both: assert property (disable iff (rst) a |-> ((nexttime a) and (nexttime strong(never))))
    $display("p_both pass %0t", $time); else $display("p_both fail %0t", $time);
  p_ifelse: assert property (disable iff (rst) a #-# if (a) (nexttime strong(never)) else (nexttime strong(never)))
    $display("p_ifelse pass %0t", $time); else $display("p_ifelse fail %0t", $time);
  p_until_p: assert property (disable iff (rst) a |-> (a until not strong(never)))
    $display("p_until_p pass %0t", $time); else $display("p_until_p fail %0t", $time);
  p_next_p: assert property (disable iff (rst) a #-# nexttime (not strong(never)))
    $display("p_next_p pass %0t", $time); else $display("p_next_p fail %0t", $time);

  initial begin
    #6 rst = 1;
    #1 rst = 0;
    #1 $display("end");
    $finish(0);
  end
endmodule
