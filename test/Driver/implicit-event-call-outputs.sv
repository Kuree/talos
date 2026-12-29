// RUN: talos -O0 %s -o %t.o0.exe && %t.o0.exe | FileCheck %s
// RUN: talos -O3 %s -o %t.o3.exe && %t.o3.exe | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s.exe && %t.2s.exe | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t.vpir.exe && %t.vpir.exe | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpif.exe && %t.vpif.exe | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen.exe && %t.gen.exe | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc.exe && %t.bc.exe | FileCheck %s

// IEEE 1800-2023 9.4.2.2, Annex A.8.2: `@*` includes nets and variables
// appearing in subroutine calls, including write-only output actuals and
// destinations of $sformat, $swrite, $cast, $sscanf, $value$plusargs,
// std::randomize, and associative-array first/last/next/prev.
// IEEE 1800-2023 9.2.2.2.1: `always_comb` excludes variables written by the
// block and is unaffected.

module top;
  int q_task, q_func, q_cast, q_scan, q_plus, q_rand, q_first, q_next;
  int q_comb;
  string s_fmt, s_wr;
  int aa[int];
  int n_task, n_func, n_fmt, n_wr, n_cast, n_scan, n_plus, n_rand;
  int n_first, n_next, n_comb;

  task automatic e(output int r); r = 1; endtask
  function automatic int f(output int r); r = 2; return 0; endfunction

  always @* begin n_task++; e(q_task); end
  always @* begin n_func++; void'(f(q_func)); end
  always @* begin n_fmt++; $sformat(s_fmt, "A"); end
  always @* begin n_wr++; $swrite(s_wr, "B"); end
  always @* begin n_cast++; void'($cast(q_cast, 3)); end
  always @* begin n_scan++; void'($sscanf("4", "%d", q_scan)); end
  always @* begin n_plus++; void'($value$plusargs("ABSENT=%d", q_plus)); end
  always @* begin n_rand++; void'(std::randomize(q_rand) with { q_rand == 5; }); end
  always @* begin n_first++; void'(aa.first(q_first)); end
  always @* begin n_next++; void'(aa.next(q_next)); end
  always_comb begin n_comb++; e(q_comb); end

  initial begin
    aa[10] = 1; aa[20] = 2;
    #1 n_first = 0; n_next = 0;
    #1
    q_task = 7; q_func = 7; s_fmt = "x"; s_wr = "y";
    q_cast = 7; q_scan = 7; q_plus = 7; q_rand = 7;
    q_first = 99; q_next = 15;
    force q_comb = 7;
    // CHECK: star 1:1 1:2 1:A 1:B 1:3 1:4 1:7 1:5 1:10 1:20
    // CHECK-NEXT: comb 1
    #1 $display("star %0d:%0d %0d:%0d %0d:%s %0d:%s %0d:%0d %0d:%0d %0d:%0d %0d:%0d %0d:%0d %0d:%0d",
                n_task, q_task, n_func, q_func, n_fmt, s_fmt, n_wr, s_wr,
                n_cast, q_cast, n_scan, q_scan, n_plus, q_plus,
                n_rand, q_rand, n_first, q_first, n_next, q_next);
    $display("comb %0d", n_comb);
    release q_comb;
    $finish(0);
  end
endmodule
