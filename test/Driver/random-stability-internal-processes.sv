// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 18.14.1: compiler-created internal processes ($strobe,
// $fstrobe, $monitor, $fmonitor, delayed/event/repeat/managed NBAs, clocking
// drives, deferred assertions, procedural assign/force, procedural concurrent
// assertions, expect, covergroup clocking samplers, async PLA, and reactive
// assertion actions) must not advance the parent process's RNG, while real
// fork blocks, extern forkjoin calls, and class new still do.

`timescale 1ns/1ns

class Box;
  rand int v;
endclass

interface ifc;
  extern forkjoin task ping(output int out);
endinterface

module child(ifc bus);
  task bus.ping(output int out);
    out = 1;
  endtask
endmodule

module top;
  bit clk = 0;
  bit a = 0, b = 0, c = 0, d = 0, f = 0;
  logic [0:1] pla_in = 2'b11;
  logic [0:1] pla_out;
  logic [0:1] pla_mem [0:1] = '{2'b11, 2'b01};
  string s = "";
  int q[$];
  int fd;
  int def_hits = 0;
  int fj_out = 0;
  int unsigned baseline;
  int unsigned r_strobe, r_fstrobe, r_monitor, r_fmonitor;
  int unsigned r_nba_delay, r_nba_event, r_nba_repeat, r_nba_managed;
  int unsigned r_cb, r_assign, r_force, r_deferred, r_assert_prop, r_expect;
  int unsigned r_cg, r_pla;
  int unsigned r_fork_join, r_fork_any, r_fork_none, r_forkjoin, r_class_new;

  ifc bus();
  child c1(bus);

  clocking cb @(posedge clk);
    default input #1 output #1;
    input a;
    output b;
  endclocking

  covergroup cg_t @(posedge clk);
    coverpoint a;
  endgroup

  always #5 clk = ~clk;

  function automatic void hit(int n);
    def_hits = def_hits + n;
  endfunction

  task automatic reseed(int seed);
    process p;
    p = process::self();
    p.srandom(seed);
  endtask

  program prg;
    int prog_hits = 0;
    function automatic void phit(int n);
      prog_hits = prog_hits + n;
    endfunction
    initial begin
      process p;
      int unsigned pbase, pimm, pdef;
      p = process::self();
      p.srandom(77);
      pbase = $urandom();

      p.srandom(77);
      assert (0) else phit(1);
      pimm = $urandom();

      p.srandom(77);
      assert #0 (0) else phit(2);
      pdef = $urandom();

      #1;
      $display("prog_ok=%0d prog_hits=%0d", (pimm == pbase) && (pdef == pbase), prog_hits);
      #30;
    end
  endprogram

  initial begin
    cg_t cg;
    Box bx;
    fd = $fopen("/dev/null", "w");

    reseed(101);
    baseline = $urandom();

    reseed(101);
    $strobe("s");
    r_strobe = $urandom();

    reseed(101);
    $fstrobe(fd, "fs");
    r_fstrobe = $urandom();

    reseed(101);
    $monitor("m=%0d", a);
    r_monitor = $urandom();

    reseed(101);
    $fmonitor(fd, "fm=%0d", a);
    r_fmonitor = $urandom();

    reseed(101);
    c <= #2 1'b1;
    r_nba_delay = $urandom();

    reseed(101);
    c <= @(posedge clk) 1'b0;
    r_nba_event = $urandom();

    reseed(101);
    c <= repeat (2) @(posedge clk) 1'b1;
    r_nba_repeat = $urandom();

    reseed(101);
    s <= #1 "ok";
    q <= @(posedge clk) '{1, 2};
    r_nba_managed = $urandom();

    reseed(101);
    cb.b <= 1'b1;
    cb.b <= ##1 1'b0;
    r_cb = $urandom();

    reseed(101);
    assign d = a;
    r_assign = $urandom();
    deassign d;

    reseed(101);
    force f = a;
    r_force = $urandom();
    release f;

    reseed(101);
    assert #0 (0) else hit(1);
    assert final (0) else $display("af");
    unique if (1'b0) hit(100);
    r_deferred = $urandom();

    reseed(101);
    assert property (@(posedge clk) 1'b1);
    r_assert_prop = $urandom();

    reseed(101);
    expect (@(posedge clk) 1'b1);
    r_expect = $urandom();

    reseed(101);
    cg = new;
    r_cg = $urandom();

    reseed(101);
    $async$and$array(pla_mem, pla_in, pla_out);
    r_pla = $urandom();

    reseed(101);
    fork
      begin end
    join
    r_fork_join = $urandom();

    reseed(101);
    fork
      begin end
    join_any
    r_fork_any = $urandom();

    reseed(101);
    fork
      begin end
    join_none
    r_fork_none = $urandom();

    reseed(101);
    bus.ping(fj_out);
    r_forkjoin = $urandom();

    reseed(101);
    bx = new;
    r_class_new = $urandom();

    #20;
    $display("internal_ok=%0d",
      (r_strobe == baseline) &&
      (r_fstrobe == baseline) &&
      (r_monitor == baseline) &&
      (r_fmonitor == baseline) &&
      (r_nba_delay == baseline) &&
      (r_nba_event == baseline) &&
      (r_nba_repeat == baseline) &&
      (r_nba_managed == baseline) &&
      (r_cb == baseline) &&
      (r_assign == baseline) &&
      (r_force == baseline) &&
      (r_deferred == baseline) &&
      (r_assert_prop == baseline) &&
      (r_expect == baseline) &&
      (r_cg == baseline) &&
      (r_pla == baseline));
    $display("real_advance_ok=%0d fj_out=%0d def_hits=%0d",
      (r_fork_join != baseline) &&
      (r_fork_any != baseline) &&
      (r_fork_none != baseline) &&
      (r_forkjoin != baseline) &&
      (r_class_new != baseline) &&
      (r_fork_join == r_fork_any) &&
      (r_fork_join == r_fork_none) &&
      (r_fork_join == r_forkjoin),
      fj_out, def_hits);
    $fclose(fd);
    $finish;
  end
endmodule

// CHECK: prog_ok=1 prog_hits=3
// CHECK: internal_ok=1
// CHECK: real_advance_ok=1 fj_out=1 def_hits=1
