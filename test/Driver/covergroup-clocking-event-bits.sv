// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s
// RUN: not talos -O3 -DTEST_DYNAMIC_BITS %s -o %t 2>&1 | FileCheck --check-prefix=ERR %s
// RUN: not talos -O3 -DTEST_QUEUE_COUNT %s -o %t 2>&1 | FileCheck --check-prefix=ERR %s

// IEEE 1800-2023 19.3, 20.6.2, 20.7: fixed-size $bits and constant-folded array
// queries in a covergroup clocking event (including through a helper) fold
// without evaluating their operands, while dynamic $bits and non-constant
// system calls remain diagnosed.
// CHECK: 100 100 100 100 0
// ERR: error: covergroup clocking-event primary and iff calls must be transitively read-only with statically materializable dependencies

module top;
  typedef logic [2:0] elem_t;
  typedef struct packed { bit [1:0] a; bit b; } rec_t;
  bit clk, x = 1;
  bit [7:0] v;
  int fixed_arr[2:5];
  rec_t r;
  int calls = 0;

  function automatic bit [2:0] side_effect();
    calls++;
    return 3'b001;
  endfunction

  function automatic int helper_width();
    return $bits(side_effect());
  endfunction

  clocking cb @(posedge clk);
    input v;
  endclocking

  covergroup cg_cb @(posedge cb.v[$bits(x)]);
    cp: coverpoint x { bins hit = {1}; }
  endgroup

  covergroup cg_plain @(posedge v[$bits(side_effect())] iff ($size(fixed_arr) == 4 && $low(fixed_arr) == 2));
    cp: coverpoint x { bins hit = {1}; }
  endgroup

  covergroup cg_type @(posedge v[$bits(elem_t) + $bits(r.a) - $size(fixed_arr)]);
    cp: coverpoint x { bins hit = {1}; }
  endgroup

  covergroup cg_helper @(posedge v[helper_width()]);
    cp: coverpoint x { bins hit = {1}; }
  endgroup

`ifdef TEST_DYNAMIC_BITS
  bit q[$];
  covergroup cg_dyn @(posedge v[$bits(q)]);
    cp: coverpoint x { bins hit = {1}; }
  endgroup
`endif

`ifdef TEST_QUEUE_COUNT
  bit q[$];
  covergroup cg_cnt @(posedge v[$countones(q)]);
    cp: coverpoint x { bins hit = {1}; }
  endgroup
`endif

  cg_cb c1;
  cg_plain c2;
  cg_type c3;
  cg_helper c4;
  initial begin
    #1 clk = 1; #1 clk = 0;
    c1 = new;
    c2 = new;
    c3 = new;
    c4 = new;
    #1 v = 8'b0000_0010;
    #1 clk = 1; #1 clk = 0;
    #1 v = 8'b0000_1000;
    #1 $display("%0.0f %0.0f %0.0f %0.0f %0d",
                c1.cp.get_inst_coverage(), c2.cp.get_inst_coverage(),
                c3.cp.get_inst_coverage(), c4.cp.get_inst_coverage(), calls);
    $finish(0);
  end
endmodule
