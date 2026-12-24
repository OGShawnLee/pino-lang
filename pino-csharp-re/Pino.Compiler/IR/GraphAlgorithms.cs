namespace Pino.Compiler.IR;

internal static class GraphAlgorithms {
  // Iterative Tarjan traversal. Component IDs follow sink-first completion order.
  internal static List<List<int>> StronglyConnectedComponents(List<int>[] edges, out int[] sccId) {
    int n = edges.Length;
    int[] index = new int[n];
    int[] lowlink = new int[n];
    bool[] onStack = new bool[n];
    sccId = new int[n];
    Array.Fill(index, -1);
    Array.Fill(sccId, -1);

    var tarjanStack = new Stack<int>();
    var callStack = new Stack<(int Node, int EdgeIdx)>();
    var sccs = new List<List<int>>();
    int nextIndex = 0;

    for (int start = 0; start < n; start++) {
      if (index[start] != -1) {
        continue;
      }

      index[start] = lowlink[start] = nextIndex++;
      onStack[start] = true;
      tarjanStack.Push(start);
      callStack.Push((start, 0));

      while (callStack.Count > 0) {
        (int v, int edgeIdx) = callStack.Pop();
        List<int> adj = edges[v];
        if (edgeIdx < adj.Count) {
          callStack.Push((v, edgeIdx + 1));
          int w = adj[edgeIdx];
          if (index[w] == -1) {
            index[w] = lowlink[w] = nextIndex++;
            onStack[w] = true;
            tarjanStack.Push(w);
            callStack.Push((w, 0));
          } else if (onStack[w] && index[w] < lowlink[v]) {
            lowlink[v] = index[w];
          }
        } else {
          if (lowlink[v] == index[v]) {
            int id = sccs.Count;
            var members = new List<int>();
            while (true) {
              int w = tarjanStack.Pop();
              onStack[w] = false;
              sccId[w] = id;
              members.Add(w);
              if (w == v) {
                break;
              }
            }
            sccs.Add(members);
          }

          if (callStack.Count > 0) {
            int parent = callStack.Peek().Node;
            if (lowlink[v] < lowlink[parent]) {
              lowlink[parent] = lowlink[v];
            }
          }
        }
      }
    }

    return sccs;
  }
}
