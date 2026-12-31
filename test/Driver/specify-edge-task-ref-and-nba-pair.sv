// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 10.4.2, 13.5.2, 30.5.3, 30.7: tasks writing through `ref`
// formals apply procedural specify paths (and fall back cleanly for non-path
// targets), and future nonblocking assignment pairs separated by at least the
// path delay preserve both transitions.
// CHECK: ref=11/11/10 fallback=1/1 nba=8,18/8,18/18,28

`timescale 1ns/1ns

module m_ref_imm(input wire a, d, output logic y = 0, output logic aux = 0);
  task automatic send(ref logic q); q = d; endtask
  always @(posedge a) begin
    logic local_tmp = 0;
    send(y);
    send(aux);
    send(local_tmp);
    if (local_tmp !== d) $fatal(1, "automatic ref fallback failed");
  end
  specify (posedge a => (y : d)) = 6; endspecify
endmodule

module m_ref_delay(input wire a, d, output logic y = 0);
  task automatic send(ref logic q); #1 q = d; endtask
  always @(posedge a) send(y);
  specify (posedge a => (y : d)) = 6; endspecify
endmodule

module m_ref_wait(input wire a, b, g, d, output logic y = 0);
  task automatic send(ref logic q); @(posedge g); q = d; endtask
  always @(posedge a) send(y);
  specify
    (posedge a => (y : d)) = 6;
    (posedge b => (y : d)) = 3;
  endspecify
endmodule

module m_task_pair(input wire a, d, output logic y = 0);
  task automatic send(); y <= #3 d; y <= #13 0; endtask
  always @(posedge a) send();
  specify (posedge a => (y : d)) = 2; endspecify
endmodule

module m_direct_pair(input wire a, d, output logic y = 0);
  always @(posedge a) begin y <= #3 d; y <= #13 0; end
  specify (posedge a => (y : d)) = 2; endspecify
endmodule

module m_reset_nba(input wire a, b, d, output logic y = 0);
  always @(posedge a) y = d;
  always @(posedge b) begin y <= #3 d; y <= #13 0; end
  specify (posedge a => (y : d)) = 6; endspecify
endmodule

module top;
  bit a = 0, b = 0, g = 0, d = 1;
  bit rb = 0, rd = 0, ra = 0;
  wire y_imm, y_aux, y_del, y_wait, y_tp, y_dp, y_rn;
  int t_imm = -1, t_del = -1, t_wait = -1;
  int tp_hi = -1, tp_lo = -1, dp_hi = -1, dp_lo = -1, rn_hi = -1, rn_lo = -1;
  int aux_at5 = 0;

  m_ref_imm u1(a, d, y_imm, y_aux);
  m_ref_delay u2(a, d, y_del);
  m_ref_wait u3(a, b, g, d, y_wait);
  m_task_pair u4(a, d, y_tp);
  m_direct_pair u5(a, d, y_dp);
  m_reset_nba u6(ra, rb, rd, y_rn);

  always @(posedge y_imm) t_imm = $time;
  always @(posedge y_del) t_del = $time;
  always @(posedge y_wait) t_wait = $time;
  always @(posedge y_tp) tp_hi = $time;
  always @(negedge y_tp) if ($time > 0) tp_lo = $time;
  always @(posedge y_dp) dp_hi = $time;
  always @(negedge y_dp) if ($time > 0) dp_lo = $time;
  always @(posedge y_rn) rn_hi = $time;
  always @(negedge y_rn) if ($time > 0) rn_lo = $time;

  initial begin
    #5 a = 1;
    #0 aux_at5 = (y_aux === 1'b1);
    #1 ra = 1;
    #1 b = 1;
    #2 g = 1;
    #5 rd = 1;
    #1 rb = 1;
    #25 $display("ref=%0d/%0d/%0d fallback=%0d/%b nba=%0d,%0d/%0d,%0d/%0d,%0d",
                 t_imm, t_del, t_wait, aux_at5, y_aux,
                 tp_hi, tp_lo, dp_hi, dp_lo, rn_hi, rn_lo);
    $finish(0);
  end
endmodule
