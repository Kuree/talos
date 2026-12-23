// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// An always_comb runs again only for the elements of an unpacked array of nets
// that it reads, also when it reads them through a virtual interface or in a
// function (IEEE 1800-2023 9.2.2.2.1, 11.5.3, 25.9).
interface bus;
  logic [3:0] p = 0, q = 0;
  wire logic [3:0] n[2][3];
  assign n[0][1] = p;
  assign n[1][2] = q;
endinterface

module top;
  bus i(), j();
  virtual bus v = i;
  logic [3:0] p = 0, q = 0;
  wire logic [3:0] n[2][3];
  assign n[0][1] = p;
  assign n[1][2] = q;
  logic [3:0] element, part, row, called, own;
  int elements, parts, rows, calls, owns, column = 1;

  function logic [3:0] get();
    return v.n[1][2];
  endfunction
  function logic [3:0] get_own();
    return n[1][2];
  endfunction

  always_comb begin element = v.n[0][1]; elements++; end
  always_comb begin part = 4'(v.n[1][2][3:2]); parts++; end
  always_comb begin row = v.n[0][column]; rows++; end
  always_comb begin called = get(); calls++; end
  always_comb begin own = get_own(); owns++; end

  task show(string step);
    #1 $display("%s: %h/%0d %h/%0d %h/%0d %h/%0d %h/%0d", step, element,
                elements, part, parts, row, rows, called, calls, own, owns);
  endtask

  initial begin
    // CHECK: idle: 0/1 0/1 0/1 0/1 0/1
    show("idle");
    i.p = 5;
    p = 5;
    // CHECK-NEXT: p: 5/2 0/1 5/2 0/1 0/1
    show("p");
    i.q = 1;
    q = 1;
    // CHECK-NEXT: q low: 5/2 0/1 5/2 1/2 1/2
    show("q low");
    i.q = 9;
    // CHECK-NEXT: q high: 5/2 2/2 5/2 9/3 1/2
    show("q high");
    v = j;
    // CHECK-NEXT: handle: 0/3 0/3 0/3 0/4 1/2
    show("handle");
    j.q = 4;
    // CHECK-NEXT: other: 0/3 1/4 0/3 4/5 1/2
    show("other");
  end
endmodule
