// RUN: talos -O1 %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1, 11.5.3: always_comb is sensitive to the longest
// static prefix of what it reads. A change of another element of an unpacked
// array, or of another field of an unpacked struct, does not run it again; a
// change of the part it reads does, and so does any element change when the
// index is not constant.

module top;
  typedef struct {
    logic [3:0] a;
    logic [3:0] b;
  } s_t;
  logic [3:0] m[3];
  s_t s;
  int i = 0;
  int element = 0, field = 0, dynamic = 0;
  function void count_element(logic value); element++; endfunction
  function void count_field(logic value); field++; endfunction
  function void count_dynamic(logic value); dynamic++; endfunction
  always_comb count_element(m[0][0]);
  always_comb count_field(s.a[0]);
  always_comb count_dynamic(m[i][1]);
  initial begin
    #1 m[2] = 1;
    s.b = 1;
    #1 $display("siblings: element=%0d field=%0d dynamic=%0d", element, field,
                dynamic);
    m[0] = 1;
    s.a = 1;
    #1 $display("read parts: element=%0d field=%0d dynamic=%0d", element,
                field, dynamic);
    #1 $finish;
  end
endmodule

// CHECK: siblings: element=1 field=1 dynamic=2
// CHECK-NEXT: read parts: element=2 field=2 dynamic=3
