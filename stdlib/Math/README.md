# STD::Math

Solve a linear system with partial pivoting and check the solution by multiplying it back. The two entries printed are 4 and 11.

```pino
import STD::Math

fn main {
  val a = Math::from_rows([[0.0, 2.0], [3.0, 4.0]]):unwrap()
  val x = Math::lu_solve(a, [4.0, 11.0]):unwrap()
  val check = Math::matvec(a, x):unwrap()
  println(check[0])
  println(check[1])
}
```

Use finite floating-point inputs. The example unwraps known valid results. For external data, handle `Result::Failure` or propagate it with `?`.

## Vectors

- `dot(a, b)`, `cosine_similarity(a, b)`, `vec_add(a, b)`, `vec_sub(a, b)` and `axpy(alpha, x, y)` return results and require equal lengths. AXPY computes alpha times x plus y. Cosine similarity rejects zero vectors.
- `norm` computes a scaled Euclidean norm. `l1_norm` sums absolute values. `vec_scale(a, factor)` returns a new vector.
- `argmin` and `argmax` return the first matching index or -1 for empty input.
- `linspace(start, stop, n)` includes both endpoints for n greater than one. A single point gives start. `arange(start, stop, step)` excludes stop and supports descending ranges. A zero step gives an empty vector.
- `softmax` and `log_softmax` subtract the maximum before exponentiation. `sigmoid`, `relu` and `gelu` operate on individual floats.

## Matrices and factorizations

`zeros(rows, cols)`, `ones(rows, cols)`, `eye(n)`, `from_rows(rows)` and `from_flat(rows, cols, data)` return a result containing a matrix with positive dimensions. Indexing starts at zero. Element (i, j) occupies `data[i * cols + j]`. Use `get(a, i, j)` and `set(mut a, i, j, value)` for checked access.

`add`, `sub` and `hadamard` require matching shapes. `scale(a, factor)`, `transpose`, `matvec`, `matmul` and square-matrix `trace` also return results. `frobenius_norm` returns a float directly.

- `lu_solve` and `inv` reject zero pivots after partial pivoting. `det` returns zero for singular matrices. For ill-conditioned systems, check the residual.
- `cholesky` returns the lower triangle L for a symmetric positive definite matrix A = L Lᵀ.
- `qr` requires full column rank and at least as many rows as columns. The thin factors `q` and `r` use modified Gram-Schmidt with reorthogonalization.

## Numerical methods

`simpson(f, a, b, n)` needs a positive even interval count. `bisect(f, a, b, tol, max_iter)` needs a continuous function with a bracketed root and uses absolute interval tolerance. Both accept `fn (float) -> float`.

`erf` uses Abramowitz and Stegun 7.1.26 with absolute error below 1.5e-7. `normal_cdf` is the standard normal CDF. `lgamma` approximates the natural log of the absolute gamma function by the Lanczos formula and reflection.

`fft(re, im)` and `ifft(re, im)` accept equally sized, nonempty power-of-two vectors. The result holds real and imaginary parts in `re` and `im`. The forward transform uses a negative phase. The inverse divides by the length.
