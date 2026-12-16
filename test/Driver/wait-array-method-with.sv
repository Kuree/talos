// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 7.12: an array method's `with` clause binds its iterator
// within the call, so a wait or an event control can use one; it watches the
// array (9.4.2, 9.4.3). A foreach index the clause reads is the loop's.

module top;
  int e[], f[], g[], h[];
  initial begin
    e = new[2]; f = new[2]; g = new[2]; h = new[2];
    fork
      begin wait (e.find(x) with (x == 7).size() != 0) $display("%0t find", $time); end
      begin
        wait (f.sum() with (int'(item == 7)) != 0) $display("%0t sum", $time);
      end
      begin
        @(g.find_first_index() with (item > 3).size())
          $display("%0t first %p", $time, g.find_first_index() with (item > 3));
      end
      begin
        foreach (h[i])
          wait (h.sum() with (int'(item == i + 4)) != 0)
            $display("%0t foreach %0d", $time, i);
      end
    join_none
    #1 e[0] = 1; f[0] = 1; g[0] = 1; h[0] = 1;
    #1 e[1] = 7; f[1] = 7; g[1] = 4; h[1] = 4;
    #1 h[0] = 5;
    #1 $display("%0t end", $time);
    $finish;
  end
endmodule

// CHECK-NOT: {{^1 }}
// CHECK-DAG: 2 find
// CHECK-DAG: 2 sum
// CHECK-DAG: 2 first '{1}
// CHECK-DAG: 2 foreach 0
// CHECK-DAG: 3 foreach 1
// CHECK: 4 end
