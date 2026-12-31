// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// Each bit member changes only at 4, 5, 6 and 7, even when the two reads
// cover the entire array (6.11.2, 7.3.1, 9.4.2). An event or a queue
// element beside the reads must not make X and Z visible. Only @* also runs for
// the X at 3 and the Z at 8, since it waits for all of the union (9.4.2.2).
module top;
  typedef union packed { bit [7:0] b; logic [7:0] raw; } U;
  U pair[2], single[1];
  event go;
  string q[$] = {""};
  int comb, latch, star;
  function automatic bit [7:0] read_pair();
    return pair[0].b | pair[1].b;
  endfunction

  always_comb comb = $time + 100 * (read_pair() | go.triggered);
  always_latch if (q[0] == "") latch = $time + 100 * single[0].b;
  always @* star = $time + 100 * (single[0].b | go.triggered);

  initial begin
    #1 pair[0].raw = 0; pair[1].raw = 0; single[0].raw = 0;
    #1 pair[0].raw = 'x; single[0].raw = 'x;
    #1 pair[1].raw = 'z; single[0].raw = 'z;
    #1 $display("%0d %0d %0d", comb, latch, star);
    pair[1].raw = 1; single[0].raw = 1;
    #1 $display("%0d %0d %0d", comb, latch, star);
    pair[1].raw <= 'x; single[0].raw <= 'x;
    #1 $display("%0d %0d %0d", comb, latch, star);
    pair[0].raw = 1; single[0].raw = 1;
    #1 pair[0].raw = 0; single[0].raw = 0;
    #1 pair[1].raw = 0; single[0].raw = 'z;
    #1 $display("%0d %0d %0d", comb, latch, star);
  end
  // CHECK: 0 0 3
  // CHECK-NEXT: 104 104 104
  // CHECK-NEXT: 5 5 5
  // CHECK-NEXT: 7 7 8
endmodule
