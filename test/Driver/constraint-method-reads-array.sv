// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O0 %s -o %t/o0
// RUN: %t/o0 | FileCheck %s
// RUN: talos --execution-tier=native -O3 %s -o %t/o3
// RUN: %t/o3 | FileCheck %s

// A method that a constraint calls through a handle may read elements of its
// arrays, as in a loop over them (IEEE 1800-2023 18.5.11).
module top;
  class Table;
    int fixed[4] = '{1, 2, 3, 4};
    int list[$] = '{10, 20, 30};
    int names[string];
    function int total();
      int sum = 0;
      foreach (fixed[i]) sum += fixed[i];
      foreach (list[i]) sum += list[i];
      return sum;
    endfunction
    function int first(int count);
      int sum = 0;
      for (int i = 0; i < count; i++) sum += fixed[i];
      return sum;
    endfunction
    function int count();
      return list.size() + names.num() * 100;
    endfunction
    function int beyond(int i); return list[i] + 7; endfunction
  endclass
  class Packet;
    rand int y, z, w, v;
    rand bit [1:0] n;
    Table tab = new;
    constraint c {
      y == tab.total();
      n == 3;
      z == tab.first(n);
      w == tab.count();
      v == tab.beyond(9);
    }
  endclass
  Packet p = new;
  int ok;
  initial begin
    ok = p.randomize();
    // CHECK: 1 70 6 3 7
    $display("%0d %0d %0d %0d %0d", ok, p.y, p.z, p.w, p.v);
    p.tab.list.push_back(5);
    p.tab.names["a"] = 1;
    p.tab.fixed[1] = 0;
    ok = p.randomize();
    // CHECK-NEXT: 1 73 4 104 7
    $display("%0d %0d %0d %0d %0d", ok, p.y, p.z, p.w, p.v);
  end
endmodule
