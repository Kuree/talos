// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// always @* waits on the elements of an object's containers also when its
// statement copies, fills or iterates containers of its own or of another
// type, none of which is the one that it reads (IEEE 1800-2023 9.4.2.2, 7.9).

typedef int table_type[int];
typedef int numbers[$];

class holder;
  table_type tables[$];
  numbers lists[$];
endclass

module top;
  holder object;
  table_type other;
  numbers plain;
  int result[5], total;

  always @* begin
    automatic table_type copy;
    copy = other;
    copy[9] = 1;
    result[0] = object.tables[0].size() * 10 + object.lists[0].size();
  end
  always @* begin
    foreach (other[i]) total += 0;
    result[1] = object.tables[0].size() * 10 + object.lists[0].size();
  end
  always @* begin
    automatic numbers copy;
    copy = plain;
    copy.push_back(3);
    copy[0] = 4;
    result[2] = object.tables[0].size() * 10 + object.lists[0].size();
  end
  always @* begin
    automatic table_type literal = '{1: 2, default: 3};
    literal[5] = 1;
    result[3] = object.tables[0].size() * 10 + object.lists[0].size();
  end
  always @* begin
    total = other.sum();
    result[4] = object.tables[0].size() * 10 + object.lists[0].size();
  end

  task show;
    #1 $display("%p", result);
  endtask

  initial begin
    object = new;
    object.tables.push_back('{1: 1});
    object.lists.push_back('{1});
    // CHECK: '{11, 11, 11, 11, 11}
    show;
    object.tables[0][7] = 1;
    // CHECK: '{21, 21, 21, 21, 21}
    show;
    object.lists[0].push_back(3);
    // CHECK: '{22, 22, 22, 22, 22}
    show;
    object.tables.push_front('{1: 1, 2: 2, 3: 3});
    // CHECK: '{32, 32, 32, 32, 32}
    show;
    object.tables[0].delete(1);
    // CHECK: '{22, 22, 22, 22, 22}
    show;
    $finish(0);
  end
endmodule
