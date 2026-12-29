// RUN: talos-opt %s --talos-sim-prune-assigned-containers | FileCheck %s

// IEEE 1800-2023 9.4.2. A dynamic index stays within its storage root and
// subrange, and a class property cannot alias design storage or another
// property.
!q = !simulation.queue<i32, 0>
!pair = !simulation.unpacked_array<0 : 1 x !q>
!record = !simulation.unpacked_struct<[#simulation.field<name = "a", type = !pair, ordinal = 0, packedOffset = 0>, #simulation.field<name = "b", type = !q, ordinal = 1, packedOffset = 0>]>
!ref = !simulation.ref<!q>
!pairRef = !simulation.ref<!pair>
!recordRef = !simulation.ref<!record>
!box = !simulation.class_handle<@Box>
!other = !simulation.class_handle<@Other>
!boxField = !simulation.managed_ref<!q, @Box>
!otherField = !simulation.managed_ref<!q, @Other>
!ctx = !simulation.context

module {
  simulation.design @storage_and_fields {
    simulation.class.decl @Box id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @Box_a of @Box at 0 : !q <{is_static = false, is_weak = false}>
    simulation.class.decl @Other id 2 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @Other_a of @Other at 0 : !q <{is_static = false, is_weak = false}>

    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !pair design hierarchy "top.a"
    simulation.storage.decl 1 in 0 : !q design hierarchy "top.w"
    simulation.storage.decl 2 in 0 : !record design hierarchy "top.s"
    simulation.storage.decl 3 in 0 : !pair design hierarchy "top.watched_pair"
    simulation.storage.decl 4 in 0 : !box design hierarchy "top.box"
    simulation.storage.decl 5 in 0 : !other design hierarchy "top.other"

    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 2 in 0 always hierarchy "top.watch_storage"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.write_dynamic"
    simulation.code_unit.decl 4 in 0 initial hierarchy "top.write_direct"

    simulation.func @root(%c: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %a = simulation.context.storage %c[0] : !pairRef
      %w = simulation.context.storage %c[1] : !ref
      %s = simulation.context.storage %c[2] : !recordRef
      %wp = simulation.context.storage %c[3] : !pairRef
      %b = simulation.context.storage %c[4] : !simulation.ref<!box>
      %p0 = simulation.spawn @watch_storage(%c, %w, %s, %wp) : !ctx, !ref, !recordRef, !pairRef -> !simulation.process
      %p1 = simulation.spawn @write_dynamic(%c, %a, %w, %s, %wp, %b) : !ctx, !pairRef, !ref, !recordRef, !pairRef, !simulation.ref<!box> -> !simulation.process
      simulation.return
    }

    simulation.func private @watch_storage(%c: !ctx {simulation.capture_kind = 0 : i32},
        %w: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %s: !recordRef {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64},
        %wp: !pairRef {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64})
        <{code_unit_id = 2 : i64, entry_kind = 3 : i32}> {
      cf.br ^wait
    ^wait:
      %wv = simulation.ref.load %w : !ref -> !q
      %ww = simulation.managed.watch container_size %wv : !q
      %sb = simulation.ref.subelement %s[[1]] : !recordRef -> !ref
      %sbv = simulation.ref.load %sb : !ref -> !q
      %sbw = simulation.managed.watch container_size %sbv : !q
      %wp1 = simulation.ref.subelement %wp[[1]] : !pairRef -> !ref
      %wp1v = simulation.ref.load %wp1 : !ref -> !q
      %wp1w = simulation.managed.watch container_size %wp1v : !q
      simulation.suspend.any %w, %ww, %sb, %sbw, %wp1, %wp1w edges [0, 0, 0, 0, 0, 0] to ^wait : !ref, !simulation.managed_watch, !ref, !simulation.managed_watch, !ref, !simulation.managed_watch
    }

    // CHECK-LABEL: simulation.func private @write_dynamic(
    // a[i] has a different root from w: pruned.
    // CHECK: %[[V:.+]] = simulation.ref.load %arg2
    // CHECK: simulation.ref.array_element %arg1
    // CHECK-NEXT: simulation.container.clone %[[V]] :
    // s.a[i] is disjoint from s.b in the same root: pruned.
    // CHECK: simulation.ref.subelement %arg3
    // CHECK-NEXT: simulation.ref.array_element
    // CHECK-NEXT: simulation.container.clone %[[V]] :
    // watched_pair[i] overlaps watched_pair[1]: kept.
    // CHECK: %[[WP:.+]] = simulation.ref.array_element %arg4
    // CHECK-NEXT: %[[WPOLD:.+]] = simulation.ref.load %[[WP]]
    // CHECK-NEXT: simulation.container.clone %[[V]], %[[WPOLD]] :
    // Box.a is a class field, disjoint from design storage watches: pruned.
    // CHECK: simulation.class.field_ref {{.*}}[@Box_a]
    // CHECK-NEXT: simulation.container.clone %[[V]] :
    simulation.func private @write_dynamic(%c: !ctx {simulation.capture_kind = 0 : i32},
        %a: !pairRef {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %w: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %s: !recordRef {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64},
        %wp: !pairRef {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64},
        %b: !simulation.ref<!box> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64})
        <{code_unit_id = 3 : i64, entry_kind = 1 : i32}> {
      %i = arith.constant 0 : i65
      %v = simulation.ref.load %w : !ref -> !q

      %ae = simulation.ref.array_element %a[%i] : (!pairRef, i65) -> !ref
      %aold = simulation.ref.load %ae : !ref -> !q
      %ac = simulation.container.clone %v, %aold : (!q, !q) -> !q
      simulation.ref.store %ac to %ae : !q, !ref

      %sa = simulation.ref.subelement %s[[0]] : !recordRef -> !pairRef
      %sae = simulation.ref.array_element %sa[%i] : (!pairRef, i65) -> !ref
      %saold = simulation.ref.load %sae : !ref -> !q
      %sac = simulation.container.clone %v, %saold : (!q, !q) -> !q
      simulation.ref.store %sac to %sae : !q, !ref

      %wpe = simulation.ref.array_element %wp[%i] : (!pairRef, i65) -> !ref
      %wpold = simulation.ref.load %wpe : !ref -> !q
      %wpc = simulation.container.clone %v, %wpold : (!q, !q) -> !q
      simulation.ref.store %wpc to %wpe : !q, !ref

      %obj = simulation.ref.load %b : !simulation.ref<!box> -> !box
      %fref = simulation.class.field_ref %obj[@Box_a] : !box -> !boxField
      %fold = simulation.managed.load %fref : !boxField -> !q
      %fc = simulation.container.clone %v, %fold : (!q, !q) -> !q
      simulation.managed.store %fc to %fref : !q, !boxField
      simulation.return
    }

    // A direct context.storage projection with a dynamic index needs no caller
    // verification to prove its root is disjoint from w.
    // CHECK-LABEL: simulation.func @write_direct(
    // CHECK: simulation.ref.array_element
    // CHECK-NEXT: simulation.container.clone %{{.+}} :
    simulation.func @write_direct(%c: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 4 : i64, entry_kind = 1 : i32}> {
      %i = arith.constant 0 : i65
      %w = simulation.context.storage %c[1] : !ref
      %v = simulation.ref.load %w : !ref -> !q
      %a = simulation.context.storage %c[0] : !pairRef
      %ae = simulation.ref.array_element %a[%i] : (!pairRef, i65) -> !ref
      %aold = simulation.ref.load %ae : !ref -> !q
      %ac = simulation.container.clone %v, %aold : (!q, !q) -> !q
      simulation.ref.store %ac to %ae : !q, !ref
      simulation.return
    }
  }

  simulation.design @field_watches {
    simulation.class.decl @Box id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @Box_a of @Box at 0 : !q <{is_static = false, is_weak = false}>
    simulation.class.decl @Other id 2 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @Other_a of @Other at 0 : !q <{is_static = false, is_weak = false}>

    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !box design hierarchy "top.box"
    simulation.storage.decl 1 in 0 : !other design hierarchy "top.other"
    simulation.storage.decl 2 in 0 : !q design hierarchy "top.unwatched"

    simulation.code_unit.decl 1 in 0 always hierarchy "top.watch_box"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.write_fields"

    simulation.func @watch_box(%c: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 3 : i32}> {
      %b = simulation.context.storage %c[0] : !simulation.ref<!box>
      cf.br ^wait
    ^wait:
      %obj = simulation.ref.load %b : !simulation.ref<!box> -> !box
      %fref = simulation.class.field_ref %obj[@Box_a] : !box -> !boxField
      %fw = simulation.managed.watch field %fref : !boxField
      %isNull = simulation.managed.is_null %obj : (!box) -> i1
      %null = simulation.managed.null : !q
      cf.cond_br %isNull, ^join(%null : !q), ^load
    ^load:
      %val = simulation.managed.load %fref : !boxField -> !q
      cf.br ^join(%val : !q)
    ^join(%merged: !q):
      %cw = simulation.managed.watch container_size %merged : !q
      simulation.suspend.any %b, %fw, %cw edges [0, 0, 0] to ^wait : !simulation.ref<!box>, !simulation.managed_watch, !simulation.managed_watch
    }

    // CHECK-LABEL: simulation.func @write_fields(
    // Box_a is watched: kept.
    // CHECK: %[[BREF:.+]] = simulation.class.field_ref {{.*}}[@Box_a]
    // CHECK-NEXT: %[[BOLD:.+]] = simulation.managed.load %[[BREF]]
    // CHECK-NEXT: simulation.container.clone %{{.+}}, %[[BOLD]] :
    // Other_a is a different class field: pruned.
    // CHECK: simulation.class.field_ref {{.*}}[@Other_a]
    // CHECK-NEXT: simulation.container.clone %{{.+}} :
    // Design storage is disjoint from class field watches: pruned.
    // CHECK: simulation.container.clone %{{.+}} :
    // CHECK-NEXT: simulation.ref.store
    simulation.func @write_fields(%c: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %u = simulation.context.storage %c[2] : !ref
      %v = simulation.ref.load %u : !ref -> !q

      %b = simulation.context.storage %c[0] : !simulation.ref<!box>
      %bobj = simulation.ref.load %b : !simulation.ref<!box> -> !box
      %bref = simulation.class.field_ref %bobj[@Box_a] : !box -> !boxField
      %bold = simulation.managed.load %bref : !boxField -> !q
      %bc = simulation.container.clone %v, %bold : (!q, !q) -> !q
      simulation.managed.store %bc to %bref : !q, !boxField

      %o = simulation.context.storage %c[1] : !simulation.ref<!other>
      %oobj = simulation.ref.load %o : !simulation.ref<!other> -> !other
      %oref = simulation.class.field_ref %oobj[@Other_a] : !other -> !otherField
      %oold = simulation.managed.load %oref : !otherField -> !q
      %oc = simulation.container.clone %v, %oold : (!q, !q) -> !q
      simulation.managed.store %oc to %oref : !q, !otherField

      %uold = simulation.ref.load %u : !ref -> !q
      %uc = simulation.container.clone %v, %uold : (!q, !q) -> !q
      simulation.ref.store %uc to %u : !q, !ref
      simulation.return
    }
  }
}
