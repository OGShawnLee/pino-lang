using Pino.Compiler.Checking;

namespace Pino.Compiler.IR;

public sealed partial class IrLowerer {
  private IrFuncId? _httpServer;

  // Keep the backedge and callback on the ordinary PIR execution path. Only
  // individual socket and codec operations cross the runtime boundary.
  private IrFuncId GetOrSynthesizeHttpServer(IrTypeId handlerType, IrTypeId resultType) {
    if (_httpServer is { } existing) return existing;

    var types = _compilation.Types;
    var prelude = _compilation.Prelude;
    var error = types.GetUnion(prelude.IOErrorUnion);
    var peer = types.GetUnion(prelude.OptionUnion, [ResourceType.TCPStream]);
    var listenType = InternType(types.GetUnion(prelude.ResultUnion, [ResourceType.TCPListener, error]));
    var acceptType = InternType(types.GetUnion(prelude.ResultUnion, [peer, error]));
    var decodedType = InternType(types.GetUnion(prelude.OptionUnion, [types.HTTPRequest]));

    var fn = _module.AddFunction(ReserveFunctionName("__pino_http_serve"), [
        new IrParam("addr", _types.String, IrParamOwnership.Owned),
        new IrParam("handler", handlerType, IrParamOwnership.Owned),
    ], resultType, ModuleStateEffects.ReadWrite);
    _httpServer = fn.Id;
    var fb = new FunctionBuilder(this, fn, _compilation.RootModel);

    void Branch(IrTempId union, IrBasicBlock present, IrBasicBlock absent) {
      var tag = fb.AddTemp(_types.Int);
      fb.Emit(new UnionTag(tag, union));
      fb.Terminate(new Switch(tag, [(0, present.Id), (1, absent.Id)], null));
    }

    IrTempId Payload(IrTempId union, TypeSymbol type, int variant = 0) {
      var field = fb.AddTemp(InternType(type));
      fb.Emit(new UnionField(field, union, variant, 0));
      return field;
    }

    void Fail(IrTempId source) {
      var failure = fb.AddTemp(resultType);
      fb.Emit(new UnionNew(failure, 1, [Payload(source, error, 1)], UnionAllocRegion(resultType)));
      fb.Terminate(new Ret(failure));
    }

    var bound = fb.NewBlock();
    var listenFailed = fb.NewBlock();
    var accept = fb.NewBlock();
    var accepted = fb.NewBlock();
    var acceptFailed = fb.NewBlock();
    var stopped = fb.NewBlock();
    var read = fb.NewBlock();
    var handle = fb.NewBlock();
    var close = fb.NewBlock();

    var handler = fb.AddSlot("handler", handlerType);
    fb.Emit(new StoreSlot(handler, IrOperand.FromParam(1)));
    var listening = fb.AddTemp(listenType);
    fb.Emit(new CallRuntime(listening, IrRuntimeOp.TcpListen, [IrOperand.FromParam(0)], AllocRegion.Heap));
    Branch(listening, bound, listenFailed);

    fb.SwitchTo(listenFailed);
    Fail(listening);

    fb.SwitchTo(bound);
    var listener = Payload(listening, ResourceType.TCPListener);
    fb.Terminate(new Br(accept.Id));

    fb.SwitchTo(accept);
    var next = fb.AddTemp(acceptType);
    fb.Emit(new CallRuntime(next, IrRuntimeOp.HttpAccept, [listener], AllocRegion.Heap));
    Branch(next, accepted, acceptFailed);

    fb.SwitchTo(acceptFailed);
    fb.Emit(new CallRuntime(null, IrRuntimeOp.TcpListenerClose, [listener], AllocRegion.Stack));
    Fail(next);

    fb.SwitchTo(accepted);
    var maybeStream = Payload(next, peer);
    Branch(maybeStream, read, stopped);

    fb.SwitchTo(stopped);
    fb.Emit(new CallRuntime(null, IrRuntimeOp.TcpListenerClose, [listener], AllocRegion.Stack));
    var success = fb.AddTemp(resultType);
    fb.Emit(new UnionNew(success, 0, [], UnionAllocRegion(resultType)));
    fb.Terminate(new Ret(success));

    fb.SwitchTo(read);
    var stream = Payload(maybeStream, ResourceType.TCPStream);
    var decoded = fb.AddTemp(decodedType);
    fb.Emit(new CallRuntime(decoded, IrRuntimeOp.HttpReadRequest, [stream], AllocRegion.Heap));
    Branch(decoded, handle, close);

    fb.SwitchTo(handle);
    var request = Payload(decoded, types.HTTPRequest);
    var callback = fb.AddTemp(handlerType);
    fb.Emit(new LoadSlot(callback, handler));
    var response = fb.AddTemp(InternType(types.HTTPResponse));
    fb.Emit(new CallClosure(response, callback, [request]));
    fb.Emit(new CallRuntime(null, IrRuntimeOp.HttpWriteResponse, [stream, response], AllocRegion.Heap));
    fb.Terminate(new Br(close.Id));

    fb.SwitchTo(close);
    fb.Emit(new CallRuntime(null, IrRuntimeOp.TcpStreamClose, [stream], AllocRegion.Stack));
    fb.Terminate(new Br(accept.Id));
    FinalizeFunctionBody(fb, default);
    return fn.Id;
  }
}
