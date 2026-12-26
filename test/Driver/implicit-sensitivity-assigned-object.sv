// RUN: talos -O3 %s -o %t.exe && %t.exe | FileCheck %s
// RUN: talos -O1 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1, 9.4.2.2: always_comb and @* do not wait for a
// handle that only selects the object that an assignment writes. They wait for
// an index in the target, and for a handle that is read as well.

class Box;
  int value, other, list[2];
endclass

module top;
  int data = 1, index, sink;
  int runs[7], seen[7], star, star_element;
  Box member = new, element = new, group = new, delayed = new;
  Box compound = new, copied = new, starred = new, starred_element = new;
  Box handles[2], another = new, apart = new;

  always_comb begin runs[0]++; member.value = data; end
  always_comb begin runs[1]++; element.list[index] = data; end
  always_comb begin runs[2]++; handles[index].value = data; end
  always_comb begin runs[3]++; {group.value, sink} = {data, data}; end
  always_comb begin runs[4]++; delayed.value <= data; end
  always_comb begin runs[5]++; compound.value += data; end
  always_comb begin runs[6]++; copied.value = copied.other; end
  always @* begin star++; starred.value = data; end
  always @* begin star_element++; starred_element.list[index] = 1; end

  task show(string what);
    $write("%s:", what);
    foreach (runs[i]) $write(" %0d", runs[i] - seen[i]);
    $display(" @* %0d %0d", star, star_element);
    seen = runs;
  endtask

  initial begin
    handles = '{another, another};
    #1 seen = runs; star = 0; star_element = 0;
    member = another; element = another; group = another; delayed = another;
    starred = another; starred_element = apart; handles[0] = member;
    #1 show("written");
    compound = another; copied = another;
    #1 show("read");
    index = 1;
    #1 show("index");
    data = 2;
    #1 show("data");
  end
endmodule

// CHECK: written: 0 0 0 0 0 0 0 @* 0 0
// CHECK-NEXT: read: 0 0 0 0 0 1 1 @* 0 0
// CHECK-NEXT: index: 0 1 1 0 0 0 0 @* 0 1
// CHECK-NEXT: data: 1 1 1 1 1 1 0 @* 1 1
