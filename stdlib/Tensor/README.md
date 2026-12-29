# STD::Tensor

Train a two-layer classifier on XOR. The predictions should be 0, 1, 1 and 0 in input order.

```pino
from STD::Tensor import MLP2, from_flat

fn main {
  val x = from_flat([4, 2], [0.0, 0.0, 0.0, 1.0, 1.0, 0.0, 1.0, 1.0]):unwrap()
  val labels = [0, 1, 1, 0]
  var model = MLP2::init_seeded(2, 16, 2, 42):unwrap()
  for _ in 300 { model:train_step(x, labels, 0.2):unwrap() }
  for label in model:predict_classes(x):unwrap() { println(label) }
}
```

## Layout and operations

Create contiguous row-major floats with `zeros(shape)`, `ones(shape)`, `full(shape, value)`, `arange(start, stop, step)` or `from_flat(shape, data)`. Use positive dimensions. An empty shape represents one scalar. A range excludes its stop and must yield at least one element.

The fields `shape`, `strides` and `data` describe the layout. Use constructors to keep them consistent. `numel(x)` returns the element count. `at(x, indices)` accepts one zero-based index per axis. `reshape(x, shape)` preserves element order and count. `transpose_2d(x)` materializes a contiguous transposed matrix.

- `add`, `sub` and `mul` require identical shapes. `scale(x, factor)` multiplies by a scalar.
- `matmul(a, b)` uses STD::Math for an M by K matrix times a K by N matrix. `broadcast_add_row(x, bias)` accepts a bias of shape [C] or [1, C] for [N, C] input.
- `sum_all` and `mean_all` return floats. For [N, C] input, `sum_rows` returns shape [N], `sum_cols` returns [C] and `argmax_rows` gives the first maximizing column per row.

## Differentiation and training

`relu_backward(x, grad)` and `sigmoid_backward(x, grad)` use the original inputs to `relu` and `sigmoid`. The derivative of ReLU at zero is set to zero. `mse_loss(pred, target)` averages over every element and `mse_grad` differentiates with respect to predictions.

`softmax_rows` converts logits to probabilities. Pass raw logits and one zero-based class index per row to `cross_entropy_loss` and `softmax_cross_entropy_grad`. Both use the batch mean and subtract each row maximum for stability.

`LinearLayer::init_seeded(inputs, outputs, seed)` uses Xavier uniform weights and zero bias. For an input batch x, `layer:forward(x)` computes x times weights plus bias. Pass x and the upstream gradient to `layer:backward(x, grad)` to obtain gradients for `input`, `weights` and `bias`. Apply `layer:sgd_update(gradients, rate)` to a mutable layer after computing the gradients.

`MLP2::init_seeded(inputs, hidden, classes, seed)` connects two linear layers with ReLU. `forward` returns logits. `train_step` returns the loss before one full-batch SGD update. `predict_classes` returns the highest-scoring class per row.

Shape-sensitive and training operations return results. Handle errors or propagate them with `?` when dimensions or labels come from external data.
