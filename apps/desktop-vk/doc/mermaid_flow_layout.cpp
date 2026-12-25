#include "doc/mermaid_layout_internal.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <queue>
#include <ranges>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "doc/mermaid_shapes.hpp"

namespace orangutan::vkui::mermaid::detail {
namespace {

constexpr std::size_t kMaxDummyNodes = 2048U;

struct PairKey {
  std::size_t a{0U};
  std::size_t b{0U};
  bool operator==(const PairKey&) const noexcept = default;
};

struct PairHash {
  std::size_t operator()(PairKey k) const noexcept {
    return (k.a * 1315423911ULL) ^ (k.b + 0x9E3779B9ULL);
  }
};

}  // namespace

DiagramScene layout_flowchart(const FlowchartDiagram& fc, const DiagramPalette& pal, TextMeasurer& measurer) {
  DiagramScene scene{};
  if (fc.nodes.empty()) {
    return scene;
  }

  const bool is_state = (fc.kind == DiagramKind::state);
  const bool horizontal = (fc.direction == FlowDirection::lr || fc.direction == FlowDirection::rl);
  const bool reversed_axis = (fc.direction == FlowDirection::bt || fc.direction == FlowDirection::rl);

  std::unordered_map<std::string, std::size_t> node_id_to_idx;
  node_id_to_idx.reserve(fc.nodes.size());
  for (std::size_t i = 0U; i < fc.nodes.size(); ++i) {
    node_id_to_idx.emplace(fc.nodes[i].id, i);
  }

  const std::size_t sg_count = fc.subgraphs.size();
  std::unordered_map<std::string, std::size_t> sg_id_to_idx;
  sg_id_to_idx.reserve(sg_count);
  for (std::size_t i = 0U; i < sg_count; ++i) {
    sg_id_to_idx.emplace(fc.subgraphs[i].id, i);
  }

  // Dense parent index per subgraph; rejects self-parents so corrupted inputs cannot cycle.
  std::vector<int> sg_parent_idx(sg_count, -1);
  for (std::size_t s = 0U; s < sg_count; ++s) {
    if (fc.subgraphs[s].parent_id.empty()) {
      continue;
    }
    if (const auto it = sg_id_to_idx.find(fc.subgraphs[s].parent_id); it != sg_id_to_idx.end() && it->second != s) {
      sg_parent_idx[s] = static_cast<int>(it->second);
    }
  }

  auto lookup_sg_idx = [&sg_id_to_idx](const std::string& id) -> int {
    if (id.empty()) {
      return -1;
    }
    const auto it = sg_id_to_idx.find(id);
    return (it != sg_id_to_idx.end()) ? static_cast<int>(it->second) : -1;
  };

  auto belongs_to_sg = [&sg_parent_idx, sg_count](int node_sg, int target_sg) noexcept -> bool {
    int cur = node_sg;
    std::size_t guard = 0U;
    while (cur >= 0 && guard++ < sg_count) {
      if (cur == target_sg) {
        return true;
      }
      cur = sg_parent_idx[static_cast<std::size_t>(cur)];
    }
    return false;
  };

  std::vector<int> node_sg_idx(fc.nodes.size(), -1);
  for (std::size_t i = 0U; i < fc.nodes.size(); ++i) {
    node_sg_idx[i] = lookup_sg_idx(fc.nodes[i].subgraph_id);
  }

  std::vector<std::vector<std::size_t>> sg_members(sg_count);
  for (std::size_t s = 0U; s < sg_count; ++s) {
    const int target = static_cast<int>(s);
    for (std::size_t i = 0U; i < fc.nodes.size(); ++i) {
      if (belongs_to_sg(node_sg_idx[i], target)) {
        sg_members[s].push_back(i);
      }
    }
  }

  // Pre-measure subgraph titles once for sizing, title emission, and back-edge port clearance.
  std::vector<float> sg_title_w(sg_count, 0.0F);
  for (std::size_t s = 0U; s < sg_count; ++s) {
    if (!fc.subgraphs[s].title.empty()) {
      sg_title_w[s] = measurer.advance(fc.subgraphs[s].title, type::meta, FontStyle::semibold);
    }
  }

  auto pick_sg_anchor = [&fc, &sg_members](std::size_t sg_idx, bool prefer_entry) -> std::optional<std::size_t> {
    const auto& members = sg_members[sg_idx];
    if (members.empty()) {
      return std::nullopt;
    }
    if (prefer_entry) {
      for (const std::size_t m : members) {
        if (fc.nodes[m].shape == NodeShape::start_dot) {
          return m;
        }
      }
      return members.front();
    }
    for (const std::size_t m : members) {
      if (fc.nodes[m].shape == NodeShape::end_bullseye) {
        return m;
      }
    }
    return members.back();
  };

  struct LayoutNode {
    bool is_dummy{false};
    std::size_t orig_idx{0U};
    std::string id{};
    std::string subgraph_id{};
    int sg_idx{-1};
    NodeShape shape{NodeShape::rect};
    WrappedText label_wt{};
    std::vector<WrappedText> desc_wts{};
    float w{0.0F};
    float h{0.0F};
    int layer{0};
    int order{0};
    float primary{0.0F};
    float secondary{0.0F};
    Rect rect{};
  };

  std::vector<LayoutNode> lnodes;
  lnodes.reserve(fc.nodes.size() * 2U);

  for (std::size_t i = 0U; i < fc.nodes.size(); ++i) {
    const FlowNode& fn = fc.nodes[i];
    LayoutNode ln{
        .is_dummy = false,
        .orig_idx = i,
        .id = fn.id,
        .subgraph_id = fn.subgraph_id,
        .sg_idx = node_sg_idx[i],
        .shape = fn.shape,
    };
    const FontStyle label_font = (fn.shape == NodeShape::diamond || is_state) ? FontStyle::semibold : FontStyle::medium;
    ln.label_wt = wrap_text(fn.label, type::label, label_font, kMaxNodeTextW, measurer);
    float desc_w = 0.0F;
    float desc_h = 0.0F;
    for (const auto& d : fn.descriptions) {
      WrappedText dwt = wrap_text(d, type::meta, FontStyle::regular, kMaxNodeTextW, measurer);
      desc_w = std::max(desc_w, dwt.width);
      desc_h += dwt.height + 2.0F;
      ln.desc_wts.push_back(std::move(dwt));
    }

    const float tw = std::max(ln.label_wt.width, desc_w);
    const float th = ln.label_wt.height + (ln.desc_wts.empty() ? 0.0F : (10.0F + desc_h));

    switch (fn.shape) {
      case NodeShape::start_dot:
        ln.w = 16.0F;
        ln.h = 16.0F;
        break;
      case NodeShape::end_bullseye:
        ln.w = 22.0F;
        ln.h = 22.0F;
        break;
      case NodeShape::diamond:
        ln.w = std::max(106.0F, tw + 58.0F);
        ln.h = std::max(54.0F, th + 38.0F);
        break;
      case NodeShape::circle: {
        const float d = std::max(52.0F, std::hypot(tw, th) + 22.0F);
        ln.w = d;
        ln.h = d;
        break;
      }
      case NodeShape::double_circle: {
        const float d = std::max(60.0F, std::hypot(tw, th) + 30.0F);
        ln.w = d;
        ln.h = d;
        break;
      }
      case NodeShape::stadium:
        ln.w = std::max(86.0F, tw + 36.0F);
        ln.h = std::max(36.0F, th + 18.0F);
        break;
      case NodeShape::subroutine:
        ln.w = std::max(96.0F, tw + 42.0F);
        ln.h = std::max(36.0F, th + 18.0F);
        break;
      case NodeShape::cylinder:
        ln.w = std::max(88.0F, tw + 30.0F);
        ln.h = std::max(50.0F, th + 30.0F);
        break;
      case NodeShape::hexagon:
        ln.w = std::max(94.0F, tw + 44.0F);
        ln.h = std::max(38.0F, th + 18.0F);
        break;
      case NodeShape::parallelogram:
        ln.w = std::max(94.0F, tw + 40.0F);
        ln.h = std::max(38.0F, th + 18.0F);
        break;
      case NodeShape::rect:
      case NodeShape::rounded:
        ln.w = std::max(78.0F, tw + 28.0F);
        ln.h = std::max(36.0F, th + 18.0F);
        break;
    }
    lnodes.push_back(std::move(ln));
  }

  struct LayoutEdge {
    std::size_t orig_idx{0U};
    std::size_t src{0U};
    std::size_t dst{0U};
    std::optional<std::size_t> src_sg{};
    std::optional<std::size_t> dst_sg{};
    bool is_self_loop{false};
    bool reversed{false};
    WrappedText label_wt{};
    std::vector<std::size_t> chain{};  ///< Ordered from DAG source -> dummies -> DAG target.
  };

  std::vector<LayoutEdge> ledges;
  ledges.reserve(fc.edges.size());
  for (std::size_t ei = 0U; ei < fc.edges.size(); ++ei) {
    const FlowEdge& fe = fc.edges[ei];
    std::optional<std::size_t> s_node;
    std::optional<std::size_t> s_sg;
    if (const auto it = node_id_to_idx.find(fe.from); it != node_id_to_idx.end()) {
      s_node = it->second;
    } else if (const auto sit = sg_id_to_idx.find(fe.from); sit != sg_id_to_idx.end()) {
      s_sg = sit->second;
      s_node = pick_sg_anchor(sit->second, /*prefer_entry=*/false);
    }

    std::optional<std::size_t> d_node;
    std::optional<std::size_t> d_sg;
    if (const auto it = node_id_to_idx.find(fe.to); it != node_id_to_idx.end()) {
      d_node = it->second;
    } else if (const auto sit = sg_id_to_idx.find(fe.to); sit != sg_id_to_idx.end()) {
      d_sg = sit->second;
      d_node = pick_sg_anchor(sit->second, /*prefer_entry=*/true);
    }

    if (!s_node.has_value() || !d_node.has_value()) {
      continue;
    }
    ledges.push_back(LayoutEdge{
        .orig_idx = ei,
        .src = *s_node,
        .dst = *d_node,
        .src_sg = s_sg,
        .dst_sg = d_sg,
        .is_self_loop = (*s_node == *d_node && !s_sg.has_value() && !d_sg.has_value()),
        .label_wt = wrap_text(fe.label, type::meta, FontStyle::medium, kMaxEdgeLabelW, measurer),
    });
  }

  const std::size_t real_count = lnodes.size();

  // Phase 1: Iterative DFS cycle breaking (starting from 0-in-degree roots first).
  std::vector<std::vector<std::size_t>> orig_out(real_count);
  std::vector<int> orig_indeg(real_count, 0);
  for (std::size_t ei = 0U; ei < ledges.size(); ++ei) {
    if (ledges[ei].is_self_loop) {
      continue;
    }
    orig_out[ledges[ei].src].push_back(ei);
    ++orig_indeg[ledges[ei].dst];
  }

  struct DfsFrame {
    std::size_t node{0U};
    std::size_t next_edge{0U};
  };
  std::vector<std::uint8_t> color(real_count, 0U);  // 0=unvisited, 1=visiting, 2=visited
  std::vector<DfsFrame> dfs_stack;
  dfs_stack.reserve(real_count);

  auto run_dfs_cycle = [&color, &orig_out, &ledges, &dfs_stack](std::size_t start) {
    color[start] = 1U;
    dfs_stack.push_back(DfsFrame{.node = start, .next_edge = 0U});
    while (!dfs_stack.empty()) {
      DfsFrame& top = dfs_stack.back();
      const auto& out_edges = orig_out[top.node];
      if (top.next_edge < out_edges.size()) {
        const std::size_t ei = out_edges[top.next_edge++];
        const std::size_t v = ledges[ei].dst;
        if (color[v] == 1U) {
          ledges[ei].reversed = true;
        } else if (color[v] == 0U) {
          color[v] = 1U;
          dfs_stack.push_back(DfsFrame{.node = v, .next_edge = 0U});
        }
      } else {
        color[top.node] = 2U;
        dfs_stack.pop_back();
      }
    }
  };

  for (std::size_t i = 0U; i < real_count; ++i) {
    if (orig_indeg[i] == 0 && color[i] == 0U) {
      run_dfs_cycle(i);
    }
  }
  for (std::size_t i = 0U; i < real_count; ++i) {
    if (color[i] == 0U) {
      run_dfs_cycle(i);
    }
  }

  // Phase 2: Longest-path layer assignment on acyclic DAG (Kahn's topological sort).
  std::vector<std::vector<std::size_t>> dag_out(real_count);
  std::vector<int> dag_indeg(real_count, 0);
  for (const auto& le : ledges) {
    if (le.is_self_loop) {
      continue;
    }
    const std::size_t u = le.reversed ? le.dst : le.src;
    const std::size_t v = le.reversed ? le.src : le.dst;
    if (u == v) {
      continue;
    }
    dag_out[u].push_back(v);
    ++dag_indeg[v];
  }

  std::queue<std::size_t> q;
  for (std::size_t i = 0U; i < real_count; ++i) {
    if (dag_indeg[i] == 0) {
      q.push(i);
    }
  }
  while (!q.empty()) {
    const std::size_t u = q.front();
    q.pop();
    for (const std::size_t v : dag_out[u]) {
      lnodes[v].layer = std::max(lnodes[v].layer, lnodes[u].layer + 1);
      if (--dag_indeg[v] == 0) {
        q.push(v);
      }
    }
  }
  // Source tightening: pull pure source nodes closer to their earliest child to keep trees compact.
  for (std::size_t i = 0U; i < real_count; ++i) {
    if (orig_indeg[i] == 0 && !dag_out[i].empty() && lnodes[i].shape != NodeShape::start_dot) {
      int min_child = std::numeric_limits<int>::max();
      for (const std::size_t v : dag_out[i]) {
        min_child = std::min(min_child, lnodes[v].layer);
      }
      if (min_child != std::numeric_limits<int>::max() && min_child > lnodes[i].layer + 1) {
        lnodes[i].layer = min_child - 1;
      }
    }
  }

  int max_layer = 0;
  for (std::size_t i = 0U; i < real_count; ++i) {
    max_layer = std::max(max_layer, lnodes[i].layer);
  }

  // Phase 3: Insert bounded dummy routing waypoints for forward edges spanning > 1 layer.
  // Long back-edges (`le.reversed`) route along an outer bus so they never distort inner layer alignment.
  std::size_t dummy_count = 0U;
  for (auto& le : ledges) {
    if (le.is_self_loop) {
      continue;
    }
    const std::size_t u = le.reversed ? le.dst : le.src;
    const std::size_t v = le.reversed ? le.src : le.dst;
    le.chain.push_back(u);
    if (!le.reversed && lnodes[v].layer > lnodes[u].layer + 1) {
      const std::size_t needed = static_cast<std::size_t>(lnodes[v].layer - lnodes[u].layer - 1);
      if (needed <= kMaxDummyNodes - dummy_count) {
        const int common_sg = (lnodes[u].sg_idx == lnodes[v].sg_idx) ? lnodes[u].sg_idx : -1;
        for (int L = lnodes[u].layer + 1; L < lnodes[v].layer; ++L) {
          const std::size_t didx = lnodes.size();
          lnodes.push_back(LayoutNode{
              .is_dummy = true,
              .sg_idx = common_sg,
              .w = 10.0F,
              .h = 10.0F,
              .layer = L,
          });
          le.chain.push_back(didx);
          ++dummy_count;
        }
      }
    }
    le.chain.push_back(v);
  }

  // Build layer buckets and consecutive-layer adjacency for crossing minimization.
  const std::size_t layer_count = static_cast<std::size_t>(max_layer) + 1U;
  std::vector<std::vector<std::size_t>> layers(layer_count);
  for (std::size_t i = 0U; i < lnodes.size(); ++i) {
    layers[static_cast<std::size_t>(lnodes[i].layer)].push_back(i);
  }

  for (auto& bucket : layers) {
    std::ranges::stable_sort(bucket,
                             [&lnodes](std::size_t a, std::size_t b) { return lnodes[a].sg_idx < lnodes[b].sg_idx; });
    for (std::size_t k = 0U; k < bucket.size(); ++k) {
      lnodes[bucket[k]].order = static_cast<int>(k);
    }
  }

  std::vector<std::vector<std::size_t>> up_adj(lnodes.size());
  std::vector<std::vector<std::size_t>> down_adj(lnodes.size());
  for (const auto& le : ledges) {
    for (std::size_t k = 0U; k + 1U < le.chain.size(); ++k) {
      const std::size_t a = le.chain[k];
      const std::size_t b = le.chain[k + 1U];
      if (lnodes[b].layer == lnodes[a].layer + 1) {
        down_adj[a].push_back(b);
        up_adj[b].push_back(a);
      }
    }
  }

  // Phase 4: Crossing minimization (3 down/up barycenter sweep pairs with dense subgraph cohesion).
  std::vector<float> sg_sum(sg_count, 0.0F);
  std::vector<int> sg_cnt(sg_count, 0);
  std::vector<float> score;
  std::vector<std::pair<float, std::size_t>> keyed;

  auto sort_layer_by_neighbors =
      [&layers, &lnodes, &sg_sum, &sg_cnt, &score, &keyed, sg_count](std::size_t L,
                                                                     const std::vector<std::vector<std::size_t>>& adj) {
        auto& bucket = layers[L];
        if (bucket.size() <= 1U) {
          return;
        }
        score.resize(bucket.size());
        for (std::size_t k = 0U; k < bucket.size(); ++k) {
          const std::size_t u = bucket[k];
          if (adj[u].empty()) {
            score[k] = static_cast<float>(k);
          } else {
            float sum = 0.0F;
            for (const std::size_t nb : adj[u]) {
              sum += static_cast<float>(lnodes[nb].order);
            }
            score[k] = sum / static_cast<float>(adj[u].size());
          }
        }
        if (sg_count > 0U) {
          std::ranges::fill(sg_sum, 0.0F);
          std::ranges::fill(sg_cnt, 0);
          for (std::size_t k = 0U; k < bucket.size(); ++k) {
            const int sg = lnodes[bucket[k]].sg_idx;
            if (sg >= 0) {
              sg_sum[static_cast<std::size_t>(sg)] += score[k];
              sg_cnt[static_cast<std::size_t>(sg)] += 1;
            }
          }
        }
        keyed.clear();
        keyed.reserve(bucket.size());
        for (std::size_t k = 0U; k < bucket.size(); ++k) {
          float s = score[k];
          const int sg = lnodes[bucket[k]].sg_idx;
          if (sg >= 0) {
            const auto sgu = static_cast<std::size_t>(sg);
            if (sg_cnt[sgu] > 1) {
              const float mean = sg_sum[sgu] / static_cast<float>(sg_cnt[sgu]);
              s = mean + (s - mean) * 0.15F;
            }
          }
          keyed.emplace_back(s, bucket[k]);
        }
        std::ranges::stable_sort(keyed, [](const auto& a, const auto& b) { return a.first < b.first; });
        for (std::size_t k = 0U; k < bucket.size(); ++k) {
          bucket[k] = keyed[k].second;
          lnodes[bucket[k]].order = static_cast<int>(k);
        }
      };

  for (int sweep = 0; sweep < 3; ++sweep) {
    for (std::size_t L = 1U; L < layer_count; ++L) {
      sort_layer_by_neighbors(L, up_adj);
    }
    for (std::size_t L = layer_count; L-- > 1U;) {
      sort_layer_by_neighbors(L - 1U, down_adj);
    }
  }

  // Phase 5: Coordinate assignment (primary axis = layers, secondary axis = siblings).
  auto node_prim = [&lnodes, horizontal](std::size_t i) noexcept -> float {
    return horizontal ? lnodes[i].w : lnodes[i].h;
  };
  auto node_sec = [&lnodes, horizontal](std::size_t i) noexcept -> float {
    return horizontal ? lnodes[i].h : lnodes[i].w;
  };

  std::vector<float> layer_thick(layer_count, 0.0F);
  for (std::size_t L = 0U; L < layer_count; ++L) {
    for (const std::size_t i : layers[L]) {
      layer_thick[L] = std::max(layer_thick[L], node_prim(i));
    }
    layer_thick[L] = std::max(layer_thick[L], 16.0F);
  }

  std::vector<float> layer_gap(layer_count, horizontal ? 54.0F : 44.0F);
  for (const auto& le : ledges) {
    if (le.is_self_loop || le.reversed || le.label_wt.lines.empty() || le.chain.size() < 2U) {
      continue;
    }
    const std::size_t mid_seg = (le.chain.size() - 1U) / 2U;
    const std::size_t L =
        static_cast<std::size_t>(std::min(lnodes[le.chain[mid_seg]].layer, lnodes[le.chain[mid_seg + 1U]].layer));
    if (L + 1U < layer_count) {
      const float needed = horizontal ? (le.label_wt.width + 36.0F) : (le.label_wt.height + 32.0F);
      layer_gap[L] = std::max(layer_gap[L], needed);
    }
  }
  if (sg_count > 0U) {
    std::vector<std::uint8_t> layer_has_sg(layer_count * sg_count, 0U);
    for (std::size_t L = 0U; L < layer_count; ++L) {
      for (const std::size_t i : layers[L]) {
        if (lnodes[i].sg_idx >= 0) {
          layer_has_sg[L * sg_count + static_cast<std::size_t>(lnodes[i].sg_idx)] = 1U;
        }
      }
    }
    for (std::size_t L = 0U; L + 1U < layer_count; ++L) {
      bool boundary = false;
      for (std::size_t s = 0U; s < sg_count; ++s) {
        if (layer_has_sg[L * sg_count + s] != layer_has_sg[(L + 1U) * sg_count + s]) {
          boundary = true;
          break;
        }
      }
      if (boundary) {
        layer_gap[L] += horizontal ? 24.0F : 30.0F;
      }
    }
  }

  std::vector<float> layer_p(layer_count, 0.0F);
  float cur_p = 0.0F;
  for (std::size_t L = 0U; L < layer_count; ++L) {
    layer_p[L] = cur_p + layer_thick[L] * 0.5F;
    cur_p += layer_thick[L] + (L + 1U < layer_count ? layer_gap[L] : 0.0F);
  }
  const float total_p = cur_p;
  for (std::size_t L = 0U; L < layer_count; ++L) {
    const float p = reversed_axis ? (total_p - layer_p[L]) : layer_p[L];
    for (const std::size_t i : layers[L]) {
      lnodes[i].primary = p;
    }
  }

  auto sibling_gap = [&lnodes, horizontal](std::size_t a, std::size_t b) noexcept -> float {
    float g = (lnodes[a].is_dummy || lnodes[b].is_dummy) ? 18.0F : (horizontal ? 22.0F : 28.0F);
    if (lnodes[a].sg_idx != lnodes[b].sg_idx) {
      g += 42.0F;
    }
    return g;
  };

  for (std::size_t L = 0U; L < layer_count; ++L) {
    const auto& bucket = layers[L];
    if (bucket.empty()) {
      continue;
    }
    float x = 0.0F;
    for (std::size_t k = 0U; k < bucket.size(); ++k) {
      const std::size_t i = bucket[k];
      if (k > 0U) {
        x += sibling_gap(bucket[k - 1U], i);
      }
      lnodes[i].secondary = x + node_sec(i) * 0.5F;
      x += node_sec(i);
    }
    const float mid = x * 0.5F;
    for (const std::size_t i : bucket) {
      lnodes[i].secondary -= mid;
    }
  }

  auto enforce_layer_separation = [&layers, &lnodes, &up_adj, &down_adj, &node_sec, &sibling_gap](std::size_t L) {
    const auto& bucket = layers[L];
    if (bucket.size() <= 1U) {
      return;
    }
    float target_sum = 0.0F;
    int target_cnt = 0;
    for (const std::size_t u : bucket) {
      if (!up_adj[u].empty() || !down_adj[u].empty()) {
        float nb_sum = 0.0F;
        int nb_cnt = 0;
        for (const std::size_t nb : up_adj[u]) {
          nb_sum += lnodes[nb].secondary;
          ++nb_cnt;
        }
        for (const std::size_t nb : down_adj[u]) {
          nb_sum += lnodes[nb].secondary;
          ++nb_cnt;
        }
        target_sum += nb_sum / static_cast<float>(nb_cnt);
        ++target_cnt;
      }
    }
    const float desired_center = (target_cnt > 0) ? (target_sum / static_cast<float>(target_cnt)) : 0.0F;

    for (std::size_t k = 1U; k < bucket.size(); ++k) {
      const std::size_t prev = bucket[k - 1U];
      const std::size_t cur = bucket[k];
      const float min_s = lnodes[prev].secondary + (node_sec(prev) + node_sec(cur)) * 0.5F + sibling_gap(prev, cur);
      if (lnodes[cur].secondary < min_s) {
        lnodes[cur].secondary = min_s;
      }
    }
    const float lo = lnodes[bucket.front()].secondary - node_sec(bucket.front()) * 0.5F;
    const float hi = lnodes[bucket.back()].secondary + node_sec(bucket.back()) * 0.5F;
    const float shift = desired_center - (lo + hi) * 0.5F;
    for (const std::size_t u : bucket) {
      lnodes[u].secondary += shift;
    }
  };

  for (int iter = 0; iter < 4; ++iter) {
    for (std::size_t L = 1U; L < layer_count; ++L) {
      for (const std::size_t u : layers[L]) {
        if (!up_adj[u].empty()) {
          float avg = 0.0F;
          for (const std::size_t nb : up_adj[u]) {
            avg += lnodes[nb].secondary;
          }
          lnodes[u].secondary = avg / static_cast<float>(up_adj[u].size());
        }
      }
      enforce_layer_separation(L);
    }
    for (std::size_t L = layer_count; L-- > 1U;) {
      for (const std::size_t u : layers[L - 1U]) {
        if (!down_adj[u].empty()) {
          float avg = 0.0F;
          for (const std::size_t nb : down_adj[u]) {
            avg += lnodes[nb].secondary;
          }
          lnodes[u].secondary = avg / static_cast<float>(down_adj[u].size());
        }
      }
      enforce_layer_separation(L - 1U);
    }
  }

  for (auto& ln : lnodes) {
    const float cx = horizontal ? ln.primary : ln.secondary;
    const float cy = horizontal ? ln.secondary : ln.primary;
    ln.rect = Rect{cx - ln.w * 0.5F, cy - ln.h * 0.5F, ln.w, ln.h};
  }

  // Compute subgraph bounding boxes bottom-up (reverse declaration order puts nested subgraphs before parents).
  std::vector<Rect> sg_rects(sg_count);
  std::vector<bool> sg_valid(sg_count, false);
  for (std::size_t s = sg_count; s-- > 0U;) {
    float min_x = 1e9F;
    float min_y = 1e9F;
    float max_x = -1e9F;
    float max_y = -1e9F;
    bool any = false;
    for (const std::size_t mi : sg_members[s]) {
      const Rect& r = lnodes[mi].rect;
      min_x = std::min(min_x, r.x);
      min_y = std::min(min_y, r.y);
      max_x = std::max(max_x, r.x + r.w);
      max_y = std::max(max_y, r.y + r.h);
      any = true;
    }
    for (std::size_t child = 0U; child < sg_count; ++child) {
      if (child != s && sg_valid[child] && sg_parent_idx[child] == static_cast<int>(s)) {
        const Rect& r = sg_rects[child];
        min_x = std::min(min_x, r.x);
        min_y = std::min(min_y, r.y);
        max_x = std::max(max_x, r.x + r.w);
        max_y = std::max(max_y, r.y + r.h);
        any = true;
      }
    }
    if (any) {
      const float pad_x = 16.0F;
      const float pad_top = fc.subgraphs[s].title.empty() ? 14.0F : 32.0F;
      const float pad_bot = is_state ? 26.0F : 16.0F;
      const float title_w = fc.subgraphs[s].title.empty() ? 0.0F : (sg_title_w[s] + 28.0F);
      const float cur_w = (max_x - min_x) + pad_x * 2.0F;
      const float final_w = std::max(cur_w, title_w);
      const float extra_x = (final_w - cur_w) * 0.5F;
      sg_rects[s] = Rect{min_x - pad_x - extra_x, min_y - pad_top, final_w, (max_y - min_y) + pad_top + pad_bot};
      sg_valid[s] = true;
    }
  }

  // -------------------------------------------------------------------------
  // Emit primitives in strict back-to-front visual z-order
  // -------------------------------------------------------------------------

  // 1. Subgraph / composite state frames (outer before inner).
  const FontMetrics sg_title_fm = measurer.metrics(type::meta, FontStyle::semibold);
  const float sg_title_baseline_off = sg_title_fm.baseline_offset_for_center(20.0F);
  for (std::size_t s = 0U; s < sg_count; ++s) {
    if (!sg_valid[s]) {
      continue;
    }
    const Rect& sr = sg_rects[s];
    emit_rect(scene, sr, is_state ? 12.0F : 10.0F, pal.subgraph_fill, pal.subgraph_border, 1.0F);
    if (!fc.subgraphs[s].title.empty()) {
      if (is_state) {
        emit_line(scene, sr.x + 1.0F, sr.y + 26.0F, sr.x + sr.w - 1.0F, sr.y + 26.0F, 1.0F, pal.subgraph_border);
      }
      scene.labels.push_back(SceneLabel{
          .box = Rect{sr.x + 12.0F, sr.y + 4.0F, sg_title_w[s], 20.0F},
          .baseline = sr.y + 4.0F + sg_title_baseline_off,
          .pt = type::meta,
          .font = FontStyle::semibold,
          .color = pal.muted,
          .text = fc.subgraphs[s].title,
          .selectable = false,
      });
    }
    scene.container_boxes.push_back(DiagramContainerBox{.id = fc.subgraphs[s].id, .rect = sr});
  }

  // 2. Edges + arrowheads + de-collided edge labels.
  struct PendingEdgeLabel {
    Rect pill{};
    WrappedText wt{};
  };
  std::vector<PendingEdgeLabel> edge_labels;

  std::unordered_map<PairKey, std::vector<std::size_t>, PairHash> pair_groups;
  for (std::size_t ei = 0U; ei < ledges.size(); ++ei) {
    if (!ledges[ei].is_self_loop) {
      const std::size_t a = std::min(ledges[ei].src, ledges[ei].dst);
      const std::size_t b = std::max(ledges[ei].src, ledges[ei].dst);
      pair_groups[PairKey{a, b}].push_back(ei);
    }
  }

  // Pre-sort incident forward ports once per node instead of copying & sorting per edge.
  std::vector<std::vector<std::size_t>> node_fwd_out(real_count);
  std::vector<std::vector<std::size_t>> node_fwd_in(real_count);
  for (std::size_t ei = 0U; ei < ledges.size(); ++ei) {
    const LayoutEdge& le = ledges[ei];
    if (le.is_self_loop || le.reversed) {
      continue;
    }
    const auto& grp = pair_groups[PairKey{std::min(le.src, le.dst), std::max(le.src, le.dst)}];
    if (grp.size() > 1U) {
      continue;
    }
    if (le.src < real_count && !le.src_sg.has_value()) {
      node_fwd_out[le.src].push_back(ei);
    }
    if (le.dst < real_count && !le.dst_sg.has_value()) {
      node_fwd_in[le.dst].push_back(ei);
    }
  }

  std::vector<float> out_port_off(ledges.size(), 0.0F);
  std::vector<float> in_port_off(ledges.size(), 0.0F);
  for (std::size_t u = 0U; u < real_count; ++u) {
    auto& out_list = node_fwd_out[u];
    if (out_list.size() > 1U) {
      std::ranges::stable_sort(out_list, [&lnodes, &ledges, horizontal](std::size_t a, std::size_t b) {
        const Rect& ra = lnodes[ledges[a].dst].rect;
        const Rect& rb = lnodes[ledges[b].dst].rect;
        return horizontal ? (ra.center_y() < rb.center_y()) : (ra.center_x() < rb.center_x());
      });
      const float face_span = horizontal ? lnodes[u].rect.h : lnodes[u].rect.w;
      const float spacing = std::min(12.0F, (face_span * 0.48F) / static_cast<float>(out_list.size() - 1U));
      const float half = 0.5F * static_cast<float>(out_list.size() - 1U);
      for (std::size_t rank = 0U; rank < out_list.size(); ++rank) {
        out_port_off[out_list[rank]] = (static_cast<float>(rank) - half) * spacing;
      }
    }
    auto& in_list = node_fwd_in[u];
    if (in_list.size() > 1U) {
      std::ranges::stable_sort(in_list, [&lnodes, &ledges, horizontal](std::size_t a, std::size_t b) {
        const Rect& ra = lnodes[ledges[a].src].rect;
        const Rect& rb = lnodes[ledges[b].src].rect;
        return horizontal ? (ra.center_y() < rb.center_y()) : (ra.center_x() < rb.center_x());
      });
      const float face_span = horizontal ? lnodes[u].rect.h : lnodes[u].rect.w;
      const float spacing = std::min(12.0F, (face_span * 0.48F) / static_cast<float>(in_list.size() - 1U));
      const float half = 0.5F * static_cast<float>(in_list.size() - 1U);
      for (std::size_t rank = 0U; rank < in_list.size(); ++rank) {
        in_port_off[in_list[rank]] = (static_cast<float>(rank) - half) * spacing;
      }
    }
  }

  auto place_edge_label = [&edge_labels](Pt mid, const WrappedText& wt, float parallel_offset, Pt seg_dir) {
    if (wt.lines.empty()) {
      return;
    }
    const float pw = wt.width + 12.0F;
    const float ph = wt.height + 5.0F;
    float pill_cx = mid.x;
    float pill_cy = mid.y;
    if (std::abs(parallel_offset) > 0.1F) {
      const float push = (parallel_offset > 0.0F ? 1.0F : -1.0F) * (ph * 0.48F + 2.0F);
      pill_cx += (-seg_dir.y) * push;
      pill_cy += (seg_dir.x) * push;
    }
    const float base_x = pill_cx - pw * 0.5F;
    const float base_y = pill_cy - ph * 0.5F;
    const float step = ph + 4.0F;
    Rect pill{base_x, base_y, pw, ph};
    constexpr std::array<int, 9> kOffsets{0, 1, -1, 2, -2, 3, -3, 4, -4};
    for (const int off : kOffsets) {
      const Rect cand{base_x, base_y + static_cast<float>(off) * step, pw, ph};
      const bool hit = std::ranges::any_of(edge_labels, [&cand](const PendingEdgeLabel& prev) {
        return cand.expanded(2.0F, 2.0F).intersects(prev.pill);
      });
      pill = cand;
      if (!hit) {
        break;
      }
    }
    edge_labels.push_back(PendingEdgeLabel{.pill = pill, .wt = wt});
  };

  auto clear_sg_title_offset = [&fc, &sg_valid, &sg_rects, &sg_title_w, sg_count](Rect nr, NodeShape nsh) -> float {
    const float cx = nr.center_x();
    float off = 0.0F;
    for (std::size_t s = 0U; s < sg_count; ++s) {
      if (!sg_valid[s] || fc.subgraphs[s].title.empty()) {
        continue;
      }
      const Rect& sr = sg_rects[s];
      if (sr.y < nr.y && sr.y + sr.h > nr.y) {
        const float tx0 = sr.x + 8.0F;
        const float tx1 = sr.x + 12.0F + sg_title_w[s] + 8.0F;
        if (cx + off >= tx0 && cx + off <= tx1) {
          const float max_off = (nsh == NodeShape::stadium) ? std::max(0.0F, nr.w * 0.5F - nr.h * 0.5F)
                                                            : std::max(0.0F, nr.w * 0.5F - 12.0F);
          off = std::min(tx1 - cx, max_off);
        }
      }
    }
    return off;
  };

  int back_lane_idx = 0;
  std::vector<int> self_loop_count(real_count, 0);
  for (std::size_t ei = 0U; ei < ledges.size(); ++ei) {
    const LayoutEdge& le = ledges[ei];
    const FlowEdge& fe = fc.edges[le.orig_idx];
    const float stroke_w = (fe.style == EdgeStyle::thick) ? 1.85F : 1.25F;

    if (le.is_self_loop) {
      const Rect& nr = lnodes[le.src].rect;
      const NodeShape nsh = lnodes[le.src].shape;
      const int loop_idx = self_loop_count[le.src]++;
      const float loop_out = 28.0F + static_cast<float>(loop_idx) * 20.0F;
      const float face_span = horizontal ? nr.w : nr.h;
      const float half_span = std::min(10.0F + static_cast<float>(loop_idx) * 4.0F, face_span * 0.36F);
      std::vector<Pt> corners;
      if (horizontal) {
        const Pt p0 = shape_port_point(nr, nsh, PortFace::bottom, -half_span);
        const Pt p1 = shape_port_point(nr, nsh, PortFace::bottom, half_span);
        const float y_outer = nr.y + nr.h + loop_out;
        corners = {p0, Pt{p0.x, y_outer}, Pt{p1.x, y_outer}, p1};
      } else {
        const Pt p0 = shape_port_point(nr, nsh, PortFace::right, -half_span);
        const Pt p1 = shape_port_point(nr, nsh, PortFace::right, half_span);
        const float x_outer = nr.x + nr.w + loop_out;
        corners = {p0, Pt{x_outer, p0.y}, Pt{x_outer, p1.y}, p1};
      }
      const std::vector<Pt> smooth = sample_rounded_polyline(corners, 9.0F);
      emit_polyline_styled(scene,
                           smooth,
                           fe.style,
                           pal.edge_stroke,
                           fe.start_arrow == ArrowHead::normal ? 5.5F : 0.0F,
                           fe.end_arrow == ArrowHead::normal ? 5.5F : 0.0F);
      if (fe.start_arrow != ArrowHead::none) {
        const Pt first_a = corners[0];
        const Pt first_b = corners[1];
        const float ds = std::max(1e-4F, std::hypot(first_a.x - first_b.x, first_a.y - first_b.y));
        emit_arrowhead(scene,
                       first_a,
                       Pt{(first_a.x - first_b.x) / ds, (first_a.y - first_b.y) / ds},
                       fe.start_arrow,
                       pal.edge_stroke,
                       stroke_w);
      }
      if (fe.end_arrow != ArrowHead::none) {
        const Pt last_a = corners[corners.size() - 2U];
        const Pt last_b = corners.back();
        const float de = std::max(1e-4F, std::hypot(last_b.x - last_a.x, last_b.y - last_a.y));
        emit_arrowhead(scene,
                       last_b,
                       Pt{(last_b.x - last_a.x) / de, (last_b.y - last_a.y) / de},
                       fe.end_arrow,
                       pal.edge_stroke,
                       stroke_w);
      }
      if (!le.label_wt.lines.empty()) {
        const Pt mid{(corners[1].x + corners[2].x) * 0.5F, (corners[1].y + corners[2].y) * 0.5F};
        const float pw = le.label_wt.width + 12.0F;
        const float ph = le.label_wt.height + 5.0F;
        const Pt label_center = horizontal ? Pt{mid.x, mid.y + 4.0F + ph * 0.5F} : Pt{mid.x + 6.0F + pw * 0.5F, mid.y};
        place_edge_label(label_center, le.label_wt, 0.0F, Pt{1.0F, 0.0F});
      }
      continue;
    }

    std::vector<std::size_t> ordered_chain = le.chain;
    if (le.reversed) {
      std::ranges::reverse(ordered_chain);
    }
    if (ordered_chain.size() < 2U) {
      continue;
    }

    const auto& grp = pair_groups[PairKey{std::min(le.src, le.dst), std::max(le.src, le.dst)}];
    const Rect src_rect =
        (le.src_sg.has_value() && sg_valid[*le.src_sg]) ? sg_rects[*le.src_sg] : lnodes[ordered_chain.front()].rect;
    const NodeShape src_shape = le.src_sg.has_value() ? NodeShape::rect : lnodes[ordered_chain.front()].shape;
    const Rect dst_rect =
        (le.dst_sg.has_value() && sg_valid[*le.dst_sg]) ? sg_rects[*le.dst_sg] : lnodes[ordered_chain.back()].rect;
    const NodeShape dst_shape = le.dst_sg.has_value() ? NodeShape::rect : lnodes[ordered_chain.back()].shape;

    // 2A. Dedicated rounded-corner outer bus for cycle back-edges.
    if (le.reversed && grp.size() == 1U) {
      std::vector<Pt> corners;
      Pt label_mid{};
      if (horizontal) {
        const float span_x0 = std::min(src_rect.x, dst_rect.x) - 10.0F;
        const float span_x1 = std::max(src_rect.x + src_rect.w, dst_rect.x + dst_rect.w) + 10.0F;
        float top_bound = std::min(src_rect.y, dst_rect.y);
        for (std::size_t i = 0U; i < real_count; ++i) {
          const Rect& r = lnodes[i].rect;
          if (r.x + r.w >= span_x0 && r.x <= span_x1) {
            top_bound = std::min(top_bound, r.y);
          }
        }
        for (std::size_t s = 0U; s < sg_count; ++s) {
          if (sg_valid[s] && sg_rects[s].x + sg_rects[s].w >= span_x0 && sg_rects[s].x <= span_x1) {
            top_bound = std::min(top_bound, sg_rects[s].y);
          }
        }
        const float lane_y = top_bound - 22.0F - static_cast<float>(back_lane_idx++) * 24.0F;
        const Pt p0 = shape_port_point(src_rect, src_shape, PortFace::top, clear_sg_title_offset(src_rect, src_shape));
        const Pt p3 = shape_port_point(dst_rect, dst_shape, PortFace::top, clear_sg_title_offset(dst_rect, dst_shape));
        corners = {p0, Pt{p0.x, lane_y}, Pt{p3.x, lane_y}, p3};
        label_mid = Pt{(p0.x + p3.x) * 0.5F, lane_y};
      } else {
        const float span_y0 = std::min(src_rect.y, dst_rect.y) - 10.0F;
        const float span_y1 = std::max(src_rect.y + src_rect.h, dst_rect.y + dst_rect.h) + 10.0F;
        float right_bound = std::max(src_rect.x + src_rect.w, dst_rect.x + dst_rect.w);
        for (std::size_t i = 0U; i < real_count; ++i) {
          const Rect& r = lnodes[i].rect;
          if (r.y + r.h >= span_y0 && r.y <= span_y1) {
            right_bound = std::max(right_bound, r.x + r.w);
          }
        }
        for (std::size_t s = 0U; s < sg_count; ++s) {
          if (sg_valid[s] && sg_rects[s].y + sg_rects[s].h >= span_y0 && sg_rects[s].y <= span_y1) {
            right_bound = std::max(right_bound, sg_rects[s].x + sg_rects[s].w);
          }
        }
        const float lane_x = right_bound + 24.0F + static_cast<float>(back_lane_idx++) * 24.0F;
        const Pt p0 = shape_port_point(src_rect, src_shape, PortFace::right, 0.0F);
        const Pt p3 = shape_port_point(dst_rect, dst_shape, PortFace::right, 0.0F);
        corners = {p0, Pt{lane_x, p0.y}, Pt{lane_x, p3.y}, p3};
        label_mid = Pt{lane_x, (p0.y + p3.y) * 0.5F};
      }

      const std::vector<Pt> smooth = sample_rounded_polyline(corners, 12.0F);
      emit_polyline_styled(scene,
                           smooth,
                           fe.style,
                           pal.edge_stroke,
                           fe.start_arrow == ArrowHead::normal ? 5.5F : 0.0F,
                           fe.end_arrow == ArrowHead::normal ? 5.5F : 0.0F);
      if (fe.start_arrow != ArrowHead::none) {
        const Pt dir = horizontal ? Pt{0.0F, 1.0F} : Pt{-1.0F, 0.0F};
        emit_arrowhead(scene, corners.front(), dir, fe.start_arrow, pal.edge_stroke, stroke_w);
      }
      if (fe.end_arrow != ArrowHead::none) {
        const Pt dir = horizontal ? Pt{0.0F, 1.0F} : Pt{-1.0F, 0.0F};
        emit_arrowhead(scene, corners.back(), dir, fe.end_arrow, pal.edge_stroke, stroke_w);
      }
      place_edge_label(label_mid, le.label_wt, 0.0F, Pt{1.0F, 0.0F});
      continue;
    }

    // 2B. Parallel / bidirectional pair: separated parallel tracks.
    if (grp.size() > 1U) {
      const auto it = std::ranges::find(grp, ei);
      const std::size_t rank = (it != grp.end()) ? static_cast<std::size_t>(it - grp.begin()) : 0U;
      float parallel_offset = (static_cast<float>(rank) - 0.5F * static_cast<float>(grp.size() - 1U)) * 15.0F;
      if (le.src > le.dst) {
        parallel_offset = -parallel_offset;
      }

      Pt p0{src_rect.center_x(), src_rect.center_y()};
      Pt p1{dst_rect.center_x(), dst_rect.center_y()};
      const float dx = p1.x - p0.x;
      const float dy = p1.y - p0.y;
      const float d = std::max(1e-4F, std::hypot(dx, dy));
      const float nx = -dy / d;
      const float ny = dx / d;
      p0.x += nx * parallel_offset;
      p0.y += ny * parallel_offset;
      p1.x += nx * parallel_offset;
      p1.y += ny * parallel_offset;
      p0 = clip_ray_to_shape(src_rect, src_shape, p0, p1);
      p1 = clip_ray_to_shape(dst_rect, dst_shape, p1, p0);

      emit_polyline_styled(scene,
                           {p0, p1},
                           fe.style,
                           pal.edge_stroke,
                           fe.start_arrow == ArrowHead::normal ? 5.5F : 0.0F,
                           fe.end_arrow == ArrowHead::normal ? 5.5F : 0.0F);
      const float sd = std::max(1e-4F, std::hypot(p1.x - p0.x, p1.y - p0.y));
      const Pt udir{(p1.x - p0.x) / sd, (p1.y - p0.y) / sd};
      if (fe.start_arrow != ArrowHead::none) {
        emit_arrowhead(scene, p0, Pt{-udir.x, -udir.y}, fe.start_arrow, pal.edge_stroke, stroke_w);
      }
      if (fe.end_arrow != ArrowHead::none) {
        emit_arrowhead(scene, p1, udir, fe.end_arrow, pal.edge_stroke, stroke_w);
      }
      place_edge_label(Pt{(p0.x + p1.x) * 0.5F, (p0.y + p1.y) * 0.5F}, le.label_wt, parallel_offset, udir);
      continue;
    }

    // 2C. Standard forward edge: pre-sorted cardinal ports + cubic Bezier / rounded multi-hop path.
    const PortFace out_face = horizontal ? (reversed_axis ? PortFace::left : PortFace::right)
                                         : (reversed_axis ? PortFace::top : PortFace::bottom);
    const PortFace in_face = horizontal ? (reversed_axis ? PortFace::right : PortFace::left)
                                        : (reversed_axis ? PortFace::bottom : PortFace::top);
    const Pt p_start = shape_port_point(src_rect, src_shape, out_face, out_port_off[ei]);
    const Pt p_end = shape_port_point(dst_rect, dst_shape, in_face, in_port_off[ei]);
    const Pt axis_dir = horizontal ? Pt{reversed_axis ? -1.0F : 1.0F, 0.0F} : Pt{0.0F, reversed_axis ? -1.0F : 1.0F};

    std::vector<Pt> curve_pts;
    Pt label_mid{};
    if (ordered_chain.size() == 2U) {
      const float primary_span = horizontal ? std::abs(p_end.x - p_start.x) : std::abs(p_end.y - p_start.y);
      const float cross_span = horizontal ? std::abs(p_end.y - p_start.y) : std::abs(p_end.x - p_start.x);
      if (cross_span < 1.5F) {
        curve_pts = {p_start, p_end};
        label_mid = Pt{(p_start.x + p_end.x) * 0.5F, (p_start.y + p_end.y) * 0.5F};
      } else {
        const float ctrl = std::clamp(primary_span * 0.50F, 18.0F, 72.0F);
        const Pt c1{p_start.x + axis_dir.x * ctrl, p_start.y + axis_dir.y * ctrl};
        const Pt c2{p_end.x - axis_dir.x * ctrl, p_end.y - axis_dir.y * ctrl};
        curve_pts = sample_cubic_bezier(p_start, c1, c2, p_end, 14);
        label_mid = curve_pts[curve_pts.size() / 2U];
      }
    } else {
      std::vector<Pt> raw;
      raw.reserve(ordered_chain.size());
      raw.push_back(p_start);
      for (std::size_t k = 1U; k + 1U < ordered_chain.size(); ++k) {
        const Rect& dr = lnodes[ordered_chain[k]].rect;
        raw.push_back(Pt{dr.center_x(), dr.center_y()});
      }
      raw.push_back(p_end);
      curve_pts = sample_rounded_polyline(raw, 14.0F);
      label_mid = curve_pts[curve_pts.size() / 2U];
    }

    emit_polyline_styled(scene,
                         curve_pts,
                         fe.style,
                         pal.edge_stroke,
                         fe.start_arrow == ArrowHead::normal ? 5.5F : 0.0F,
                         fe.end_arrow == ArrowHead::normal ? 5.5F : 0.0F);

    if (fe.start_arrow != ArrowHead::none && curve_pts.size() >= 2U) {
      const float dx = curve_pts[0].x - curve_pts[1].x;
      const float dy = curve_pts[0].y - curve_pts[1].y;
      const float d = std::max(1e-4F, std::hypot(dx, dy));
      emit_arrowhead(scene, curve_pts.front(), Pt{dx / d, dy / d}, fe.start_arrow, pal.edge_stroke, stroke_w);
    }
    if (fe.end_arrow != ArrowHead::none && curve_pts.size() >= 2U) {
      const Pt prev = curve_pts[curve_pts.size() - 2U];
      const Pt tip = curve_pts.back();
      const float dx = tip.x - prev.x;
      const float dy = tip.y - prev.y;
      const float d = std::max(1e-4F, std::hypot(dx, dy));
      emit_arrowhead(scene, tip, Pt{dx / d, dy / d}, fe.end_arrow, pal.edge_stroke, stroke_w);
    }
    place_edge_label(label_mid, le.label_wt, 0.0F, axis_dir);
  }

  // 3. Real nodes (drawn after edges so opaque fills cover edge entry stubs).
  for (std::size_t i = 0U; i < real_count; ++i) {
    const LayoutNode& ln = lnodes[i];
    emit_node_shape(scene, ln.rect, ln.shape, pal, is_state);
    scene.node_boxes.push_back(DiagramNodeBox{.id = ln.id, .rect = ln.rect, .subgraph_id = ln.subgraph_id});

    if (ln.shape == NodeShape::start_dot || ln.shape == NodeShape::end_bullseye) {
      continue;
    }

    const FontStyle label_font = (ln.shape == NodeShape::diamond || is_state) ? FontStyle::semibold : FontStyle::medium;
    if (ln.desc_wts.empty()) {
      const float top_y = (ln.shape == NodeShape::cylinder)
                              ? (ln.rect.y + 12.0F + (ln.rect.h - 16.0F - ln.label_wt.height) * 0.5F)
                              : (ln.rect.y + (ln.rect.h - ln.label_wt.height) * 0.5F);
      emit_centered_lines(scene, ln.label_wt, ln.rect.center_x(), top_y, type::label, label_font, pal.text);
    } else {
      const float title_y = ln.rect.y + 8.0F;
      emit_centered_lines(scene, ln.label_wt, ln.rect.center_x(), title_y, type::label, label_font, pal.text);
      const float div_y = title_y + ln.label_wt.height + 5.0F;
      emit_line(scene, ln.rect.x + 1.0F, div_y, ln.rect.x + ln.rect.w - 1.0F, div_y, 1.0F, pal.node_border);
      float dy = div_y + 5.0F;
      for (const auto& dwt : ln.desc_wts) {
        emit_centered_lines(scene, dwt, ln.rect.center_x(), dy, type::meta, FontStyle::regular, pal.muted);
        dy += dwt.height + 2.0F;
      }
    }
  }

  // 4. Edge label knockout badges + text (borderless unless palette supplies a stroke).
  const Color sg_opaque = lerp_color(pal.canvas_bg, pal.subgraph_fill.with_alpha(1.0F), pal.subgraph_fill.a);
  for (const auto& el : edge_labels) {
    bool inside_sg = false;
    for (std::size_t s = 0U; s < sg_count; ++s) {
      if (sg_valid[s] && sg_rects[s].contains(el.pill.center_x(), el.pill.center_y())) {
        inside_sg = true;
        break;
      }
    }
    const Color knockout_bg = (inside_sg && pal.edge_label_border.a <= 0.01F) ? sg_opaque : pal.edge_label_bg;
    emit_rect(scene, el.pill, 4.0F, knockout_bg, pal.edge_label_border, pal.edge_label_border.a > 0.01F ? 1.0F : 0.0F);
    emit_centered_lines(scene,
                        el.wt,
                        el.pill.center_x(),
                        el.pill.y + (el.pill.h - el.wt.height) * 0.5F,
                        type::meta,
                        FontStyle::medium,
                        pal.muted);
  }

  // 5. State / flow notes attached to target nodes.
  for (const auto& note : fc.notes) {
    const auto it = node_id_to_idx.find(note.target_id);
    if (it == node_id_to_idx.end()) {
      continue;
    }
    const Rect& tr = lnodes[it->second].rect;
    const WrappedText wt = wrap_text(note.text, type::meta, FontStyle::regular, kMaxNoteTextW, measurer);
    const float nw = std::max(84.0F, wt.width + 22.0F);
    const float nh = std::max(28.0F, wt.height + 14.0F);
    const float nx = note.on_left ? (tr.x - nw - 26.0F) : (tr.x + tr.w + 26.0F);
    const float ny = tr.center_y() - nh * 0.5F;
    const Rect nr{nx, ny, nw, nh};
    emit_dashed_line(scene,
                     note.on_left ? (nr.x + nr.w) : (tr.x + tr.w),
                     tr.center_y(),
                     note.on_left ? tr.x : nr.x,
                     nr.center_y(),
                     1.15F,
                     pal.note_border,
                     3.5F,
                     3.5F);
    emit_note_box(scene, nr, wt, pal);
  }

  normalize_scene_bounds(scene);
  return scene;
}

}  // namespace orangutan::vkui::mermaid::detail
