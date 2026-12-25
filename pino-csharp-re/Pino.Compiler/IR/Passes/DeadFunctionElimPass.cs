using System.Collections.Immutable;

namespace Pino.Compiler.IR.Passes;

/// <summary>
/// Dead Function Elimination (DFE) pass.
/// Removes <see cref="IrFunction"/> definitions unreachable from entry, module init, test setup,
/// test entry, shutdown, closure, and interface vtable roots (such as leaf helpers fully inlined
/// by <see cref="InlinePass"/>) and compacts all <see cref="IrFuncId"/> references cleanly.
/// </summary>
public static class DeadFunctionElimPass {
  public static IrModule Run(IrModule module, bool allowTestIdRemap = false) {
    ArgumentNullException.ThrowIfNull(module);
    int n = module.Functions.Count;
    if (n == 0) {
      return module;
    }

    // Preserve script/REPL modules (no `fn main` and no `test` blocks), where top-level
    // functions may be inspected directly by tests or interactive sessions.
    if (!module.IsProgramMode && module.Tests.Count == 0) {
      return module;
    }

    // `Pino.Cli`'s test runner snapshots `IrTestEntry.FuncId` before running `IrPassPipeline`,
    // so test modules must keep `IrTestEntry.FuncId` indices stable unless remapping is opted in.
    if (module.Tests.Count > 0 && !allowTestIdRemap) {
      return module;
    }

    var reachable = new bool[n];
    var worklist = new Queue<int>();

    void Mark(IrFuncId? funcId) {
      if (funcId is { } id && (uint) id.Index < (uint) n && !reachable[id.Index]) {
        reachable[id.Index] = true;
        worklist.Enqueue(id.Index);
      }
    }

    // 1. Seed all module entry points, user `main`, tests, shutdown, and vtable targets.
    Mark(module.EntryFuncId);
    Mark(module.TestSetupFuncId);
    Mark(module.ShutdownFuncId);
    if (module.IsProgramMode) {
      for (int i = 0; i < n; i++) {
        if (string.Equals(module.Functions[i].Name, "main", StringComparison.Ordinal)) {
          Mark(module.Functions[i].Id);
        }
      }
    }

    foreach (IrFuncId initId in module.InitFuncIds) {
      Mark(initId);
    }

    foreach (IrTestEntry test in module.Tests) {
      Mark(test.FuncId);
    }

    foreach (IrVTable vt in module.VTables) {
      foreach (IrFuncId mId in vt.MethodFuncIds) {
        Mark(mId);
      }

      if (!vt.PropertyGetterFuncIds.IsDefault) {
        foreach (IrFuncId gId in vt.PropertyGetterFuncIds) {
          Mark(gId);
        }
      }

      if (!vt.PropertySetterFuncIds.IsDefault) {
        foreach (IrFuncId? sId in vt.PropertySetterFuncIds) {
          Mark(sId);
        }
      }

      Mark(vt.DropFuncId);
      Mark(vt.CloneFuncId);
      Mark(vt.EqFuncId);
      Mark(vt.ToStrFuncId);
    }

    // 2. Traverse CallDirect and ClosureMake edges from reachable functions.
    while (worklist.Count > 0) {
      int fIdx = worklist.Dequeue();
      IrFunction fn = module.Functions[fIdx];
      foreach (IrBasicBlock block in fn.Blocks) {
        foreach (IrInstruction instr in block.Instructions) {
          if (instr is CallDirect cd) {
            Mark(cd.Callee);
          } else if (instr is ClosureMake cm) {
            Mark(cm.Function);
          }
        }
      }
    }

    int liveCount = 0;
    for (int i = 0; i < n; i++) {
      if (reachable[i]) {
        liveCount++;
      }
    }

    if (liveCount == n) {
      return module;
    }

    // 3. Build old -> new IrFuncId map preserving relative order.
    var remap = new int[n];
    int nextId = 0;
    for (int i = 0; i < n; i++) {
      remap[i] = reachable[i] ? nextId++ : -1;
    }

    IrFuncId RemapId(IrFuncId oldId) => new(remap[oldId.Index]);
    IrFuncId? RemapOptionalId(IrFuncId? oldId) => oldId is { } id ? RemapId(id) : null;

    // 4. Compact module.Functions and rewrite CallDirect / ClosureMake targets in surviving bodies.
    var keptFunctions = new List<IrFunction>(liveCount);
    for (int i = 0; i < n; i++) {
      if (!reachable[i]) {
        continue;
      }

      IrFunction oldFn = module.Functions[i];
      var newFn = new IrFunction(
          new IrFuncId(remap[i]),
          oldFn.Name,
          oldFn.Parameters,
          oldFn.ReturnType,
          oldFn.ModuleStateEffects) {
        Source = oldFn.Source,
      };
      newFn.Slots.AddRange(oldFn.Slots);
      newFn.Temps.AddRange(oldFn.Temps);

      foreach (IrBasicBlock block in oldFn.Blocks) {
        List<IrInstruction> instrs = block.Instructions;
        for (int k = 0; k < instrs.Count; k++) {
          if (instrs[k] is CallDirect cd) {
            instrs[k] = cd with { Callee = RemapId(cd.Callee) };
          } else if (instrs[k] is ClosureMake cm) {
            instrs[k] = cm with { Function = RemapId(cm.Function) };
          }
        }

        newFn.Blocks.Add(block);
      }

      keptFunctions.Add(newFn);
    }

    module.Functions.Clear();
    module.Functions.AddRange(keptFunctions);

    // 5. Remap all module-level IrFuncId references.
    for (int i = 0; i < module.InitFuncIds.Count; i++) {
      module.InitFuncIds[i] = RemapId(module.InitFuncIds[i]);
    }

    module.EntryFuncId = RemapOptionalId(module.EntryFuncId);
    module.TestSetupFuncId = RemapOptionalId(module.TestSetupFuncId);
    module.ShutdownFuncId = RemapOptionalId(module.ShutdownFuncId);

    for (int i = 0; i < module.Tests.Count; i++) {
      module.Tests[i] = module.Tests[i] with { FuncId = RemapId(module.Tests[i].FuncId) };
    }

    for (int i = 0; i < module.VTables.Count; i++) {
      IrVTable vt = module.VTables[i];
      ImmutableArray<IrFuncId> methods = vt.MethodFuncIds.IsDefault
          ? vt.MethodFuncIds
          : [.. vt.MethodFuncIds.Select(RemapId)];
      ImmutableArray<IrFuncId> getters = vt.PropertyGetterFuncIds.IsDefault
          ? vt.PropertyGetterFuncIds
          : [.. vt.PropertyGetterFuncIds.Select(RemapId)];
      ImmutableArray<IrFuncId?> setters = vt.PropertySetterFuncIds.IsDefault
          ? vt.PropertySetterFuncIds
          : [.. vt.PropertySetterFuncIds.Select(RemapOptionalId)];

      module.VTables[i] = vt with {
        MethodFuncIds = methods,
        PropertyGetterFuncIds = getters,
        PropertySetterFuncIds = setters,
        DropFuncId = RemapOptionalId(vt.DropFuncId),
        CloneFuncId = RemapOptionalId(vt.CloneFuncId),
        EqFuncId = RemapOptionalId(vt.EqFuncId),
        ToStrFuncId = RemapOptionalId(vt.ToStrFuncId),
      };
    }

    return module;
  }
}
