// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe 2>%t.err | FileCheck %s
// RUN: FileCheck --check-prefix=WARN --input-file=%t.err %s

// always @* waits for each variable that its statement reads (IEEE 1800-2023
// 9.4.2.2), also for a property of an object that an associative array holds
// or that a queue holds at an index computed from its size. The wait selects
// the object with the current key, and an unknown key selects none (7.8.6),
// of which only the statement warns.

// WARN: key contains X or Z
// WARN-NOT: key contains X or Z

class item;
  int value;
  item table_[int];
endclass
typedef struct {
  item object;
  int other;
} record;

module top;
  item named[string], keyed[logic [3:0]], queue[$], owner;
  record records[string];
  string name;
  logic [3:0] key = 0;
  int index;
  int literal, chosen, known, nested, last, member;
  int runs[6];
  always @* begin
    literal = named["a"] == null ? 0 : named["a"].value;
    runs[0]++;
  end
  always @* begin
    chosen = named[name] == null ? 0 : named[name].value;
    runs[1]++;
  end
  always @* begin
    known = keyed.exists(key) ? keyed[key].value : 0;
    runs[2]++;
  end
  always @* begin
    nested = owner != null && owner.table_.exists(index) ?
             owner.table_[index].value : 0;
    runs[3]++;
  end
  always @* begin
    last = queue.size() == 0 ? 0 : queue[$].value;
    runs[4]++;
  end
  always @* begin
    member = records["a"].object == null ? 0 : records["a"].object.value;
    runs[5]++;
  end
  task show();
    #1 $display("%0d %0d %0d %0d %0d %0d %p", literal, chosen, known, nested,
                last, member, runs);
    runs = '{0, 0, 0, 0, 0, 0};
  endtask
  initial begin
    automatic item a = new, b = new;
    a.value = 1;
    b.value = 2;
    #1 owner = new;
    owner.table_[0] = a; owner.table_[1] = b;
    named["a"] = a; named["b"] = b; name = "a";
    keyed[3] = a; keyed[4] = b; key = 3;
    records["a"] = '{a, 0};
    queue = '{b, a};
    // CHECK: 1 1 1 1 1 1 '{1, 1, 1, 1, 1, 1}
    show();
    // CHECK-NEXT: 11 11 11 11 11 11 '{1, 1, 1, 1, 1, 1}
    a.value = 11; show();
    // CHECK-NEXT: 11 11 11 11 11 11 '{0, 0, 0, 0, 0, 0}
    b.value = 12; show();
    // CHECK-NEXT: 11 12 12 12 12 11
    name = "b"; key = 4; index = 1; queue = '{a, b}; show();
    // CHECK-NEXT: 21 12 12 12 12 21 '{1, 0, 0, 0, 0, 1}
    a.value = 21; show();
    // CHECK-NEXT: 21 22 22 22 22 21 '{0, 1, 1, 1, 1, 0}
    b.value = 22; show();
    // CHECK-NEXT: 0 0 0 22 0 21
    key = 'x; named.delete(); queue = '{}; show();
    // CHECK-NEXT: 0 0 0 23 0 21 '{0, 0, 0, 1, 0, 0}
    b.value = 23; show();
    $finish(0);
  end
endmodule
