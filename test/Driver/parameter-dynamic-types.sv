// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 6.20.2: a parameter with a type specification has that type,
// also when it is a dynamic array, a queue or an associative array.
package tables;
  localparam int primes[] = '{5, 6, 7};
  localparam int derived[$] = '{primes[1], primes.size()};
  function automatic int sum(int n);
    localparam int local_table[] = '{1, 2, 3};
    sum = 0;
    foreach (local_table[i]) if (i < n) sum += local_table[i];
  endfunction
endpackage
module child #(parameter int a[] = '{1}, parameter string names[$] = '{"x"});
  int early = a.size() * 10 + a[a.size() - 1];
  initial $display("%m %0d %s %0d", early, names[$], a[0]);
endmodule
class Table #(int d[] = '{9});
  static function int get(); return d[0] + d.size(); endfunction
endclass
typedef struct { int q[$]; string s; } record_t;
module top;
  import tables::*;
  // A static initializer reads the parameter of a package.
  int first = primes[2];
  localparam int counts[string] = '{"p": 1, "q": 2, default: 77};
  localparam record_t record = '{'{4, 5}, "hey"};
  localparam int rows[2][] = '{'{1}, '{2, 3}};
  localparam real reals[] = '{1.5, 2.5};
  child one();
  child #(.a('{3, 4}), .names('{"y", "z"})) two();
  child #(.a(primes)) three();
  initial begin
    automatic int copy[] = primes;
    #1;
    copy[0] = 50;
    // CHECK-DAG: top.one 11 x 1
    // CHECK-DAG: top.two 24 z 3
    // CHECK-DAG: top.three 37 x 5
    // CHECK: package 6 3 5 '{50, 6, 7} 3
    $display("package %0d %0d %0d %p %0d", derived[0], derived[1], primes[0],
             copy, sum(2));
    // CHECK: keys 2 77 2
    $display("keys %0d %0d %0d", counts["q"], counts["none"], counts.num());
    // CHECK: nested 5 hey 3 2 2.5
    $display("nested %0d %s %0d %0d %0.1f", record.q[1], record.s, rows[1][1],
             rows[1].size(), reals[1]);
    // CHECK: class 10 3
    $display("class %0d %0d", Table#()::get(), Table#('{1, 2})::get());
    // CHECK: first 7 1 0
    $display("first %0d %0d %0d", first, 6 inside {primes}, 8 inside {primes});
  end
endmodule
