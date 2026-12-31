// RUN: %talos -O3 %s -o %t.exe
// RUN: %t.exe --converge-limit=30000 | FileCheck %s
// RUN: %talos -O0 %s -o %t.exe
// RUN: %t.exe --converge-limit=30000 | FileCheck %s
// RUN: %talos -O0 --vpi=full %s -o %t.exe
// RUN: %t.exe --converge-limit=30000 | FileCheck %s
// RUN: %talos --execution-tier=bytecode %s -o %t.exe
// RUN: %t.exe --converge-limit=30000 | FileCheck %s

// Two blocks that give each other a default value and then the final one settle
// whatever else they read (IEEE 1800-2023 4.7, 9.4.2).

// CHECK: 1: 5 7 5 7 5 7 5 7
// CHECK-NEXT: 2: 0 0 0 0 0 0 0 0
// CHECK-NEXT: 3: 5 7 5 7 5 7 5 7
module top;
  int q[$] = {1};
  string s = "a";
  event e;
  bit c;
  int a0, b0, a1, b1, a2, b2, a3, b3;
  task set_a2(int v); a2 = v; endtask
  task set_b2(int v); b2 = v; endtask

  // A string.
  always_comb begin a0 = 0; if (c) a0 = b0 == 7 ? 5 : s.len() + 4; end
  always_comb begin b0 = 0; if (c) b0 = a0 == 5 ? 7 : s.len() + 6; end
  // The state of an event.
  always_comb begin a1 = 0; if (c) a1 = b1 == 7 ? 5 : 5 + int'(e.triggered); end
  always_comb begin b1 = 0; if (c) b1 = a1 == 5 ? 7 : 7 + int'(e.triggered); end
  // The call of a task.
  always_comb begin a2 = 0; if (c) set_a2(b2 == 7 ? 5 : q[0] + 4); end
  always_comb begin b2 = 0; if (c) set_b2(a2 == 5 ? 7 : q[0] + 6); end
  // The size of a queue, and @*.
  always @* begin a3 = 0; if (c) a3 = b3 == 7 ? 5 : q.size() + 4; end
  always @* begin b3 = 0; if (c) b3 = a3 == 5 ? 7 : q.size() + 6; end

  initial for (int i = 1; i <= 3; i++) begin
    #1 c = i[0];
    #1 $display("%0d: %0d %0d %0d %0d %0d %0d %0d %0d", i, a0, b0, a1, b1, a2,
                b2, a3, b3);
  end
endmodule
