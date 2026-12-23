// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// An operator whose other operand decides it is a guard as an if is: the size
// that a constraint does not restrict stays (IEEE 1800-2023 18.4, 18.5.12).
module t;
  class Base;
    rand int data[];
    rand bit on;
    rand bit [1:0] n;
    bit en;
    logic state;
    Base next;
    int wanted = 4;
  endclass
  class Or extends Base; constraint c { !en || data.size() == 4; } endclass
  class Right extends Base; constraint c { data.size() == 4 || !state; } endclass
  class Implies extends Base; constraint c { (en -> data.size() == 4); } endclass
  class Contra extends Base; constraint c { data.size() != 4 -> !en; } endclass
  class Not extends Base; constraint c { !(en && data.size() != 4); } endclass
  class Select extends Base; constraint c { en ? data.size() == 4 : on; } endclass
  class Random extends Base; constraint c { !on || data.size() == 4; } endclass
  class Value extends Base; constraint c { n == 0 || data.size() == n; } endclass
  class Null extends Base;
    constraint c { next == null || data.size() == next.wanted; }
  endclass
  class Nested extends Base;
    constraint c { if (en) { if (data.size() != 4) on; } }
  endclass
  class Limit extends Base; constraint c { if (data.size() > 3) !en; } endclass

  int bad;
  function automatic void check(Base object, string name, int kind);
    int size;
    bad = 0;
    repeat (40) begin
      object.data = new[7];
      object.en = $urandom;
      object.state = object.en;
      object.next = object.en ? object : null;
      if (!object.randomize()) bad++;
      case (kind)
        1: size = object.on ? 4 : 7;
        2: size = object.n ? object.n : 7;
        3: size = object.en && !object.on ? 4 : 7;
        default: size = object.en ? 4 : 7;
      endcase
      if (kind == 4 && object.en) bad += object.data.size() > 3;
      else bad += object.data.size() != size;
    end
    $display("%s bad %0d", name, bad);
  endfunction

  Or o = new;
  Right right = new;
  Implies implies_ = new;
  Contra contra = new;
  Not not_ = new;
  Select select = new;
  Random random = new;
  Value value = new;
  Null null_ = new;
  Nested nested = new;
  Limit limit = new;
  initial begin
    check(o, "or", 0);
    check(right, "right", 0);
    check(implies_, "implies", 0);
    check(contra, "contra", 0);
    check(not_, "not", 0);
    check(select, "select", 0);
    check(random, "random", 1);
    check(value, "value", 2);
    check(null_, "null", 0);
    check(nested, "nested", 3);
    check(limit, "limit", 4);
  end
endmodule

// CHECK: or bad 0
// CHECK-NEXT: right bad 0
// CHECK-NEXT: implies bad 0
// CHECK-NEXT: contra bad 0
// CHECK-NEXT: not bad 0
// CHECK-NEXT: select bad 0
// CHECK-NEXT: random bad 0
// CHECK-NEXT: value bad 0
// CHECK-NEXT: null bad 0
// CHECK-NEXT: nested bad 0
// CHECK-NEXT: limit bad 0
