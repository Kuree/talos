// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode --vpi=full %s -o %t && %t | FileCheck %s

interface Bus;
endinterface
module top;
  Bus b();
  typedef virtual Bus T;
  T x;
  mailbox #(T) m = new;
  initial begin
    m.put(b);
    m.get(x);
    // CHECK: received 1
    $display("received %b", x == b);
  end
endmodule
