# STD::Stats

Fit a straight line and predict the response at x = 3. The example prints approximately 7.

```pino
import STD::Math
import STD::Stats

fn main {
  val x = Math::from_rows([[0.0], [1.0], [2.0]]):unwrap()
  val model = Stats::ols_fit(x, [1.0, 3.0, 5.0]):unwrap()
  val next = Math::from_rows([[3.0]]):unwrap()
  val y = Stats::predict(model, next):unwrap()
  println(y[0])
}
```

Use finite observations. Except for `sum`, the public functions return results. Handle invalid input with a match or propagate the error with `?`. The example unwraps known valid inputs.

## Describe and compare samples

- `sum` uses compensated summation and returns zero for an empty vector. `mean`, `median`, `min_max`, `variance` and `std_dev` require data. Population variance divides by n. `variance_sample` and `std_dev_sample` use n minus one and need at least two observations.
- `quantile(xs, q)` interpolates linearly at the zero-based position q times (n minus one) for q in [0, 1]. `iqr` subtracts the first quartile from the third.
- `summary` returns `count`, `mean`, population `std`, `min`, `p25`, `p50`, `p75` and `max`. `histogram(xs, bins)` returns `edges` and `counts`. Equal-width bins include their left edge. Only the final bin includes its right edge. A constant sample uses a unit interval centered on its value.
- `zscore_normalize` uses population standard deviation. `minmax_normalize` maps to [0, 1]. Both return zeros for constant samples.
- `covariance` uses the population denominator. `pearson` and `spearman` reject constant samples. Spearman assigns the average rank to tied values. All three require equal lengths.

## Fit models

Each row of a Math matrix is an observation and each column is a feature. Pass one response per row. `ols_fit(x, y)` centers the features and fits by thin QR. Use `ols_fit_with_intercept(x, y, false)` for a regression through the origin. OLS requires full column rank after any centering.

`ridge_fit(x, y, lambda)` adds a nonnegative penalty times the squared coefficient norm to the residual sum of squares. The intercept is unpenalized. A zero penalty uses OLS. Both models expose `coefficients`, `intercept`, `r2` and `rmse`. Use `predict(model, x)` with the same feature order.

`kmeans_fit(x, k, max_iter, seed)` uses seeded k-means++ initialization and Lloyd iterations. Supply at least k distinct rows. The result includes `centroids`, zero-based `assignments` and `inertia` (sum of squared distances). Empty clusters keep their previous centers.

## Statistical inference

- `welch_t_test(a, b)` reports `t` for mean(a) minus mean(b), Welch-Satterthwaite `df` and a two-sided `p_value` using a large-sample normal approximation. Small samples can yield overly optimistic p-values. Each sample needs at least two values and at least one must have positive variance.
- `chi_square_gof(observed, expected)` returns the Pearson chi-square statistic. Supply nonnegative observed and positive expected counts on the same scale.
- `bootstrap_mean_ci(xs, resamples, alpha, seed)` samples with replacement and returns percentile bounds `lower` and `upper`. Use alpha = 0.05 for a 95% interval. Both bootstrap and k-means use local deterministic random state.
