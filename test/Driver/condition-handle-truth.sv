// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// The condition of ?: tests a handle as the one of if does: it is false for
// null (IEEE 1800-2023 6.14, 11.4.11, 15.5.5.3).
interface Bus; logic x; endinterface
class C; endclass
module top;
  Bus bus();
  event e, none = null;
  C c;
  virtual Bus v;
  process p;
  mailbox #(int) m;
  semaphore s;
  chandle h;
  // Reads each handle where the compiler cannot know it.
  function automatic void show(string name);
    $display("%s %0d%0d%0d%0d%0d%0d%0d%0d", name, e ? 1 : 2, none ? 1 : 2,
             c ? 1 : 2, v ? 1 : 2, p ? 1 : 2, m ? 1 : 2, s ? 1 : 2, h ? 1 : 2);
  endfunction
  initial begin
    // CHECK: null 12222222
    show("null");
    c = new;
    v = bus;
    p = process::self();
    m = new;
    s = new(1);
    // CHECK: set 12111112
    show("set");
    // CHECK: not 0 1 0
    $display("not %0d %0d %0d", !e, !none, !c);
    c = null;
    // CHECK: chain second
    $display("chain %s", c ? "first" : v ? "second" : "third");
  end
endmodule
