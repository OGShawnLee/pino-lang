# STD::AI

AutoReiv is a pure-Pino client for OpenAI Chat Completions and Anthropic Messages. Both clients return `Result[AIResponse, string]`. The response includes text, tool calls, stop reason, model and token usage.

## Send a message

```pino
from STD::AI import AIConfig, AIMessage, AIToolSpec, openai

fn main {
  val cfg = AIConfig {
    endpoint: "https://api.openai.com",
    api_key: env("OPENAI_API_KEY"):unwrap(),
    model: env("OPENAI_MODEL"):unwrap()
  }
  val messages = [AIMessage { role: "user", content: "Describe a solar eclipse." }]
  val reply = openai(cfg, messages, []AIToolSpec, false) or { panic(err) }
  println(reply:content)
}
```

Use `anthropic(cfg, messages, tools, stream)` with an Anthropic endpoint, key and model for Messages. Supply an origin, a base ending in `/v1`, or the full API endpoint. Use a trusted HTTPS endpoint for credentials and a Pino build with HTTPS support. Defaults are 1,024 output tokens and temperature 0.0. Choose a model that accepts these controls. The OpenAI request maps the token limit to `max_completion_tokens`. Anthropic uses `max_tokens` and API version `2023-06-01`.

## Register and dispatch tools

```pino
from STD::AI import ToolRouter, AIToolCall

struct City { name string }

fn lookup(input string) Result[string, string] {
  val city = json_decode[City](input)?
  return Result::Success(city:name:upper())
}

fn main {
  var router = ToolRouter {}
  val schema = "{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\"}},\"required\":[\"name\"]}"
  router:register("lookup", "Normalize a city name", schema, lookup):unwrap()
  val call = AIToolCall { id: "c1", name: "lookup", arguments_json: "{\"name\":\"Lima\"}" }
  println(router:dispatch(call):unwrap())
}
```

Pass `router:specs()` as the tools argument. To continue a conversation, append `reply:assistant()` to the history. For every approved call in `reply:tool_calls`, append an `AIMessage` with role `"tool"`, the matching `tool_call_id` and the result as `content`. Anthropic system prompts and tool blocks are translated automatically.

Dispatch is explicit. The router checks the name, ID and JSON object shape. Validate arguments and permissions in the handler before taking action. The supplied schema describes the tool to the model.

## Decode event streams

Setting `stream` to true requests SSE. Pino's `http_request` buffers the HTTP body, so the convenience clients return the assembled response. For a transport that delivers chunks, feed strings to `AIStream::openai()` or `AIStream::anthropic()` as they arrive.

```pino
from STD::AI import AIStream, AIResponse

fn decode(chunks []string) Result[AIResponse, string] {
  var stream = AIStream::openai()
  for chunk in chunks {
    val delta = stream:feed(chunk)?
    print(delta)
  }
  return stream:finish()
}
```

`finish()` requires the provider's terminal event and assembles tool arguments by index. The OpenAI reader selects the first choice. For a complete SSE body use `parse_openai_sse` or `parse_anthropic_sse`. For ordinary JSON use `parse_openai` or `parse_anthropic`. The `openai_request` and `anthropic_request` helpers return JSON without sending a request.

Run `pino test stdlib/AI/ai_test.pino --check-memory --strict`. The HTTP mock uses loopback and requires no provider credentials.
