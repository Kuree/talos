// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// $monitor displays its list each time an argument has another value (IEEE
// 1800-2023 21.2.3), also where only the size or an element of a queue, a
// dynamic array or an associative array changes, and only then.
module top;
  int queue[$];
  int dynamic[] = new[2];
  int keyed[int];
  int choose, idle;
  initial
    $monitor("%0t %0d %0d %0d %0d", $time, queue.size(), dynamic[1], keyed[3],
             choose > 0 ? queue[0] : -1);
  initial begin
    // CHECK: 0 0 0 0 -1
    // CHECK-NEXT: 1 1 0 0 -1
    #1 queue.push_back(4);
    // CHECK-NEXT: 2 2 0 0 -1
    #1 queue.push_back(5);
    // An element that no argument selects, and another variable, change.
    #1 queue[1] = 6;
    dynamic[0] = 1;
    idle = 1;
    // CHECK-NEXT: 4 2 8 0 -1
    #1 dynamic[1] = 8;
    // CHECK-NEXT: 5 2 9 0 -1
    #1 dynamic[1] = 9;
    // CHECK-NEXT: 6 2 9 7 -1
    #1 keyed[3] = 7;
    // CHECK-NEXT: 7 2 9 7 4
    #1 choose = 1;
    // CHECK-NEXT: 8 2 9 7 10
    #1 queue[0] = 10;
    // CHECK-NEXT: 9 2 3 7 10
    #1 dynamic = '{2, 3};
    // CHECK-NEXT: 10 0 3 7 0
    #1 queue.delete();
    // CHECK-NOT: {{.}}
    #1 $finish(0);
  end
endmodule
