// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Whole identifiers in @* and longest static prefixes in always_comb
// (9.4.2.2, 9.2.2.2.1, 11.5.3). A variable index covers all 65 queues.
module top;
  int q[$]='{1,2}, m[int]='{0:5}, bank[65][$], i, a[2][2];
  int size, count, selected, reads, star, prefix, whole;
  int qs, ac, as_;
  always_comb begin size=bank[i].size(); count++; end
  always_comb begin selected=q[0]+m[0]; reads++; end
  initial #0 forever @* begin qs=q[0]+m[0]; star++; end
  always_comb begin ac=a[0][i%2]; prefix++; end
  initial #0 forever @* begin as_=a[0][i%2]; whole++; end
  task automatic show();
    #1 $display("%0d %0d | %0d %0d %0d | %0d %0d",
                size,count,selected,reads,star,prefix,whole);
  endtask
  initial begin
    show();
    bank[64].push_back(4); q[1]=3; a[1][0]=5; show();
    bank[64].push_back(7); m[1]=4; a[0][1]=7; show();
    bank[64][0]=1; q[0]=1; i=1; show();
    i=64; q.push_front(9); show();
    bank[64].push_back(9); m[0]=7; show();
    $finish(0);
  end
endmodule

// CHECK: 0 1 | 6 1 0 | 1 0
// CHECK-NEXT: 0 2 | 6 1 1 | 1 1
// CHECK-NEXT: 0 3 | 6 1 2 | 2 2
// CHECK-NEXT: 0 4 | 6 1 2 | 3 3
// CHECK-NEXT: 2 5 | 14 2 3 | 4 4
// CHECK-NEXT: 3 6 | 16 3 4 | 4 4
