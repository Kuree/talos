// RUN: %split-file %s %t
// RUN: not talos -emit-sim %t/fork.sv -o /dev/null 2>&1 | FileCheck %s --check-prefix=FORK
// RUN: not talos -emit-sim %t/trigger.sv -o /dev/null 2>&1 | FileCheck %s --check-prefix=TRIGGER
// RUN: not talos -emit-sim %t/assign.sv -o /dev/null 2>&1 | FileCheck %s --check-prefix=ASSIGN
// RUN: not talos -emit-sim %t/disable.sv -o /dev/null 2>&1 | FileCheck %s --check-prefix=DISABLE
// RUN: not talos -emit-sim %t/virtual.sv -o /dev/null 2>&1 | FileCheck %s --check-prefix=VIRTUAL

// FORK: error: function 'spawn' starts a fork in a net delay
// TRIGGER: error: function 'notify' triggers an event in a net delay
// ASSIGN: error: function 'drive' uses procedural assign in a net delay
// DISABLE: error: function 'stop' uses disable in a net delay
// VIRTUAL: error: function 'run' schedules a nonblocking assignment in a net delay

//--- fork.sv
module top;
  int n, s;
  function automatic int spawn(int x);
    fork s = x; join_none
    return x;
  endfunction
  wire #(spawn(n)) y;
  assign y = 1;
endmodule

//--- trigger.sv
module top;
  event e;
  int n;
  function automatic int notify(int x);
    -> e;
    return x;
  endfunction
  function automatic int delay_of(int x);
    return notify(x);
  endfunction
  wire #(delay_of(n)) y;
  assign y = 1;
endmodule

//--- assign.sv
module top;
  int n, s;
  function automatic int drive(int x);
    assign s = 1;
    return x;
  endfunction
  wire #(drive(n)) y;
  assign y = 1;
endmodule

//--- disable.sv
module top;
  int n;
  function automatic int stop(int x);
    begin : b
      if (x) disable b;
    end
    return x;
  endfunction
  wire #(stop(n)) y;
  assign y = 1;
endmodule

//--- virtual.sv
module top;
  class Base;
    virtual function int run(int n); return n; endfunction
  endclass
  class Child extends Base;
    int a;
    virtual function int run(int n); a <= n; return n; endfunction
  endclass
  int n;
  Child h = new;
  Base obj = h;
  function automatic int delay_of(int x);
    return obj.run(x);
  endfunction
  wire #(delay_of(n)) y;
  assign y = 1;
endmodule
