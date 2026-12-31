// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 16.5.1, 16.9.3. The clock advances the operands of an
// expression independently of the control flow that evaluates the call.
module top;
  typedef enum int { E0 = 0, E1 = 1, E2 = 2 } E;
  bit c;
  always #5 c = !c;
  int n;
  E e = E0;
  always @(negedge c) begin
    n <= n + 1;
    e <= e.next();
  end

  int case_hits, casez_hits, item0_hits, const_case_sum;
  int rep_total, rep1_sum, if1_sum, if0_else_sum, cond_hits;
  int tern_sum, and_hits, for_init_sum, tern_false_sum;

  always @(posedge c) begin
    int j;
    case ($past($clog2(n + 1)))
      2: case_hits++;
      default: ;
    endcase
    casez ($past($clog2(n + 1)))
      2: casez_hits++;
      default: ;
    endcase
    case (1)
      $past($clog2(n + 1)) == 2: item0_hits++;
      default: ;
    endcase
    case (1)
      0: ;
      1: const_case_sum += $past($clog2(n + 1));
    endcase
    repeat ($past($clog2(n + 1)))
      rep_total++;
    repeat (1)
      rep1_sum += $past($clog2(n + 1));
    if (1)
      if1_sum += $past($clog2(n + 1));
    if (0)
      ;
    else
      if0_else_sum += $past($clog2(n + 1));
    if ($past($clog2(n + 1)) == 2)
      cond_hits++;
    tern_sum += 1 ? $past($past(n) + n) : 0;
    if (1 && ($past(e.next()) == E2))
      and_hits++;
    for (j = $past($clog2(n + 1)); j < 0; j++)
      ;
    for_init_sum += j;
    tern_false_sum += 0 ? 0 : $past($clog2(n + 1));
  end

  int skipped, repeated;
  always @(posedge c) begin
    if (n[0])
      skipped += $past($clog2(n + 1));
    repeat (2)
      repeated += $past($clog2(n + 1));
  end

  initial begin
    #56;
    $display("hits=%0d/%0d/%0d/%0d rep=%0d sums=%0d/%0d/%0d/%0d/%0d/%0d tern=%0d and=%0d",
             case_hits, casez_hits, item0_hits, cond_hits, rep_total,
             const_case_sum, rep1_sum, if1_sum, if0_else_sum, for_init_sum,
             tern_false_sum, tern_sum, and_hits);
    $display("skipped=%0d repeated=%0d", skipped, repeated);
    $finish(0);
  end
endmodule

// CHECK: hits=2/2/2/2 rep=8 sums=8/8/8/8/8/8 tern=16 and=2
// CHECK-NEXT: skipped=5 repeated=16
