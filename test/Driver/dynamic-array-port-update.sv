// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// A port connection is a continuous assignment (IEEE 1800-2023 23.3.3.2): the
// module sees each change of a dynamic array, queue or associative array on
// the other side, also one that changes the array in place (7.10.2).

typedef struct {
  int list[$];
  int scale;
} record;

module copy(input int in[$], output int out[$]);
  assign out = in;
endmodule

module total(input int list[$], input int sized[], input int keyed[string],
             input record held, input int rows[2][$], output int sum);
  always_comb begin
    sum = keyed.num() * 100000;
    foreach (list[i]) sum += list[i];
    foreach (sized[i]) sum += 10 * sized[i];
    foreach (held.list[i]) sum += held.scale * held.list[i];
    foreach (rows[i, j]) sum += 10000 * rows[i][j];
  end
endmodule

module source(output int out[$], output int rows[2][]);
  initial begin
    rows[1] = new[2];
    #1 out.push_back(1);
    #2 out[0] = 2;
    rows[1][1] = 3;
    #2 void'(out.pop_front());
  end
endmodule

module top;
  int list[$], copied[$], sized[], keyed[string], rows[2][$], sum;
  int made[$], made_rows[2][];
  record held;
  copy first(list, copied);
  total all(list, sized, keyed, held, rows, sum);
  source last(made, made_rows);
  initial begin
    #2 list.push_back(1); list.push_back(2);
    // CHECK: '{1, 2} 3 '{1} '{0, 0}
    #0 $strobe("%p %0d %p %p", copied, sum, made, made_rows[1]);
    #2 list[1] = 5;
    // CHECK-NEXT: '{1, 5} 6 '{2} '{0, 3}
    #0 $strobe("%p %0d %p %p", copied, sum, made, made_rows[1]);
    #2 list.delete(0);
    // CHECK-NEXT: '{5} 5 '{}
    #0 $strobe("%p %0d %p", copied, sum, made);
    #1 sized = new[2];
    #1 sized[1] = 1;
    // CHECK-NEXT: 15
    #1 $display("%0d", sum);
    held.scale = 100; held.list.push_back(1);
    // CHECK-NEXT: 115
    #1 $display("%0d", sum);
    held.list[0] = 2;
    // CHECK-NEXT: 215
    #1 $display("%0d", sum);
    rows[1].push_back(1);
    #1 rows[1][0] = 2;
    // CHECK-NEXT: 20215
    #1 $display("%0d", sum);
    keyed["a"] = 1;
    // CHECK-NEXT: 120215
    #1 $display("%0d", sum);
    $finish(0);
  end
endmodule
