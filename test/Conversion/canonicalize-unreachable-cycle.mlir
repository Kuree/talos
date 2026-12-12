// RUN: talos-opt %s --pass-pipeline='builtin.module(func.func(talos-native-cleanup-function))' | FileCheck %s
// RUN: talos-opt %s --pass-pipeline='builtin.module(func.func(talos-canonicalize))' | FileCheck %s

// Folding the comparison strands the loop while the latch is still on the
// worklist. Merging the header into the latch would give the add its own
// result as an operand.
module attributes {native.optimization_level = 3 : i32} {
  // CHECK-LABEL: func.func @dead_loop(
  // CHECK-NEXT: return %arg0 : i32
  func.func @dead_loop(%x: i32) -> i32 {
    %one = arith.constant 1 : i32
    %never = arith.cmpi ne, %x, %x : i32
    cf.cond_br %never, ^loop(%x : i32), ^exit
  ^loop(%i: i32):
    %again = arith.cmpi slt, %i, %x : i32
    cf.cond_br %again, ^body, ^exit
  ^body:
    %next = arith.addi %i, %one : i32
    cf.br ^loop(%next : i32)
  ^exit:
    return %x : i32
  }

  // Two remaining backedges can also substitute the same cyclic value
  // for the argument, even without merging the header.
  // CHECK-LABEL: func.func @uniform_backedges(
  // CHECK-NEXT: return %arg0 : i32
  func.func @uniform_backedges(%x: i32, %again: i1) -> i32 {
    %one = arith.constant 1 : i32
    %never = arith.constant false
    cf.cond_br %never, ^loop(%x : i32), ^exit
  ^loop(%i: i32):
    %next = arith.addi %i, %one : i32
    cf.cond_br %again, ^a, ^b
  ^a:
    cf.br ^loop(%next : i32)
  ^b:
    cf.br ^loop(%next : i32)
  ^exit:
    return %x : i32
  }

  // The branch at ^both can replace both %i and %j in one application.
  // Neither forwarded value depends on its own destination argument, but
  // substituting both would make %next its own operand.
  // CHECK-LABEL: func.func @pair(
  // CHECK-NEXT: return %arg0 : i32
  func.func @pair(%x: i32, %f: i1, %g: i1) -> i32 {
    %one = arith.constant 1 : i32
    %never = arith.constant false
    cf.cond_br %never, ^a(%x : i32), ^exit
  ^both:
    cf.cond_br %g, ^a(%next : i32), ^b(%i : i32)
  ^a(%i: i32):
    cf.cond_br %f, ^b(%i : i32), ^exit
  ^b(%j: i32):
    %next = arith.addi %j, %one : i32
    cf.cond_br %f, ^both, ^a(%next : i32)
  ^exit:
    return %x : i32
  }

  // On the default edge, the second switch can discard case 1 even though
  // %x is unknown. The three headers can then be substituted by ^all in one
  // rewrite. The use in ^tail also has to disappear with the dead loop.
  // CHECK-LABEL: func.func @triple(
  // CHECK-NEXT: return %arg0 : i32
  func.func @triple(%x: i32, %f: i1) -> i32 {
    %one = arith.constant 1 : i32
    cf.switch %x : i32, [default: ^test, 1: ^exit]
  ^test:
    cf.switch %x : i32, [default: ^exit, 1: ^a(%x : i32)]
  ^all:
    cf.switch %x : i32, [
      default: ^a(%next : i32), 0: ^b(%i : i32), 2: ^c(%j : i32)
    ]
  ^a(%i: i32):
    cf.cond_br %f, ^b(%i : i32), ^tail
  ^b(%j: i32):
    cf.cond_br %f, ^c(%j : i32), ^exit
  ^c(%k: i32):
    %next = arith.addi %k, %one : i32
    cf.cond_br %f, ^all, ^a(%next : i32)
  ^tail:
    return %i : i32
  ^exit:
    return %x : i32
  }

  // The first rewrite leaves ^stranded without predecessors but with its use
  // of %next. The second one then leaves the loop with that value alone.
  // CHECK-LABEL: func.func @detached(
  // CHECK-NEXT: return %arg0 : i32
  func.func @detached(%x: i32, %take: i1, %again: i1) -> i32 {
    %one = arith.constant 1 : i32
    %never = arith.constant false
    cf.cond_br %take, ^cut, ^exit
  ^loop(%i: i32):
    %next = arith.addi %i, %one : i32
    cf.cond_br %never, ^stranded, ^back
  ^cut:
    cf.cond_br %never, ^loop(%x : i32), ^exit
  ^stranded:
    cf.br ^loop(%next : i32)
  ^back:
    cf.cond_br %again, ^loop(%next : i32), ^exit
  ^exit:
    return %x : i32
  }

  // No operation uses its own result here: each xor undoes the other one,
  // so that either folds to itself. The latch comes first, so that the branch
  // folds before the xors are visited.
  // CHECK-LABEL: func.func @alternating(
  // CHECK-NEXT: return %arg0 : i32
  func.func @alternating(%x: i32, %key: i32, %again: i1) -> i32 {
    %never = arith.constant false
    cf.cond_br %never, ^loop(%x : i32), ^exit
  ^latch:
    cf.br ^loop(%next : i32)
  ^loop(%i: i32):
    %masked = arith.xori %key, %i : i32
    %next = arith.xori %key, %masked : i32
    call @observe(%masked) : (i32) -> ()
    cf.cond_br %again, ^latch, ^exit
  ^exit:
    return %x : i32
  }

  // The operation depends on its own result only through its regions. Both
  // branches yield that value, which makes it the operation's replacement.
  // CHECK-LABEL: func.func @nested(
  // CHECK-NEXT: return %arg0 : i32
  func.func @nested(%x: i32, %c: i1) -> i32 {
    %never = arith.constant false
    cf.cond_br %never, ^loop(%x : i32), ^exit(%x : i32)
  ^latch:
    cf.br ^loop(%next : i32)
  ^loop(%i: i32):
    %next = scf.if %c -> i32 {
      scf.yield %i : i32
    } else {
      scf.yield %i : i32
    }
    %sum = arith.addi %next, %x : i32
    cf.cond_br %c, ^latch, ^exit(%sum : i32)
  ^exit(%r: i32):
    return %r : i32
  }
  func.func private @observe(i32)
}
