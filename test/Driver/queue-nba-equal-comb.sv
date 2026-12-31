// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s && %t.2s | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t.vr && %t.vr | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vf && %t.vf | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk && %t.chk | FileCheck %s

// IEEE 1800-2023 7.10.3, 9.2.2.2, 9.4.2, 10.4.2: a nonblocking assignment to a
// queue, dynamic array, or associative array whose committed contents equal
// the current contents does not wake @* or always_comb, while still outdating
// live element references and waking on an actual content change.
module top;
  bit clk;
  int q[$] = '{1, 2};
  int q2[$] = '{1, 2};
  int qempty[$];
  int da[] = '{1, 2};
  int aa[int] = '{0: 1, default: 5};
  int step;
  int c_star, c_comb, c_star_whole, c_comb_whole, c_empty, c_da, c_aa;
  int d1, d2, d3, d4, d5, d6, d7;

  always #5 clk = !clk;
  always @(posedge clk) begin
    step <= step + 1;
    if (step == 0) begin
      q <= q;
      qempty <= qempty;
      da <= da;
      aa <= aa;
    end else if (step == 1) begin
      q <= q2;
      qempty <= '{};
    end else if (step == 2) begin
      q <= '{1, 2};
    end else if (step == 3) begin
      q <= '{1, 3};
      da <= '{1, 3};
      aa <= '{0: 2, default: 5};
    end
  end

  always @* begin c_star++; d1 = q.size() + q[0]; end
  always_comb begin c_comb = c_comb + 1 + ((q.size() + q[0]) & 0); d2 = q[0]; end
  always @* begin c_star_whole++; d3 = (q == q2); end
  always_comb begin c_comb_whole = c_comb_whole + 1 + ((q == q2) & 0); d4 = q.size(); end
  always_comb begin c_empty = c_empty + 1 + (qempty.size() & 0); d5 = qempty.size(); end
  always_comb begin c_da = c_da + 1 + (da.size() & 0); d6 = da[0]; end
  always_comb begin c_aa = c_aa + 1 + (aa.num() & 0); d7 = aa[99]; end

  task automatic hold(ref int item);
    #12 item = 99;
    $display("ref %0d %0d", item, q[0]);
  endtask

  initial begin
    fork hold(q[0]); join_none
    #1 $display("t0 %0d %0d %0d %0d %0d %0d %0d",
                c_star, c_comb, c_star_whole, c_comb_whole, c_empty, c_da, c_aa);
    #10 $display("t1 %0d %0d %0d %0d %0d %0d %0d",
                 c_star, c_comb, c_star_whole, c_comb_whole, c_empty, c_da, c_aa);
    #10 $display("t2 %0d %0d %0d %0d %0d %0d %0d",
                 c_star, c_comb, c_star_whole, c_comb_whole, c_empty, c_da, c_aa);
    #10 $display("t3 %0d %0d %0d %0d %0d %0d %0d",
                 c_star, c_comb, c_star_whole, c_comb_whole, c_empty, c_da, c_aa);
    #10 $display("t4 %0d %0d %0d %0d %0d %0d %0d",
                 c_star, c_comb, c_star_whole, c_comb_whole, c_empty, c_da, c_aa);
    $finish(0);
  end

  // CHECK: t0 0 1 0 1 1 1 1
  // CHECK-NEXT: t1 0 1 0 1 1 1 1
  // CHECK-NEXT: ref 99 1
  // CHECK-NEXT: t2 0 1 0 1 1 1 1
  // CHECK-NEXT: t3 0 1 0 1 1 1 1
  // CHECK-NEXT: t4 1 2 1 2 1 2 2
endmodule
