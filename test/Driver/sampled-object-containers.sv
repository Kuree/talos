// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

class Packet;
  int q[$] = '{1}, d[] = '{2}, m[string] = '{"k": 3};
  function void change();
    q.push_front(q[0] + 1);
    d[0]++;
    m["k"]++;
  endfunction
endclass
module top;
  Packet h = new;
  bit clk;
  function automatic int value();
    if (!h.q.size()) return 0;
    return 1000*h.q.size() + 100*h.q[0] + 10*h.d[0] + h.m["k"];
  endfunction
  always @(posedge clk) $display("%0d", $past(value()));
  initial repeat (3) begin
    #1 h.change(); clk = 1;
    #1 clk = 0;
  end
endmodule

// CHECK: 0
// CHECK-NEXT: 1123
// CHECK-NEXT: 2234
