// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/CWldSessionPrivate.h"
#include "platform/NanSign.h"
#include <utility>
#include "moho/console/CConCommand.h"
#include "moho/render/HdrRenderer.h"
#include "moho/unit/core/UserUnit.h"
#include <unordered_map>
#include <unordered_set>

/**
 * Defined at file scope (global namespace, external linkage) in CrtRuntimeExportedHelpers.cpp - shared by every legacy
 * VC8 "<container> too long" throw lane.
 */
[[noreturn]] void EngineThrowContainerTooLong(const char* message);

/**
 * Forward declaration: this symbol is referenced by the linker at global scope (not inside namespace moho), so its
 * definition stays at global scope near the end of this file.
 */
moho::CommandModeData* func_GetRightMouseButtonAction(
  moho::CommandModeData* out,
  moho::MouseInfo* mouseInfo,
  int modifiers,
  moho::CWldSession* wldSession
);
namespace moho
{

  /**
   * Command-waypoint drawing parameters; see the declarations in CWldSession.h
   * for the per-symbol addresses. All seven are zero at image load and stay so
   * until `UICommandGraph::LoadWaypointParams` imports them.
   */
  std::int32_t ui_CurveSegments = 20;
  bool ui_DrawPathPreview = false;
  bool ui_PathPreview = false;

  /**
   * Initial values from the shipped .data; commandwaypoint.lua may override the
   * waypoint/path ones (UICommandGraph::LoadPathParams), missing keys keep these.
   */
  float ui_CurveSmoothness = 50.0f;
  float ui_PathSmoothness = 2.0f;
  float ui_MaxTextLOD = 80.0f;
  std::int32_t ui_CommandGraphMaxNodeUnits = 1;

  /**
   * Degenerate-length cutoff `RecomputeDrawNodeOrientation` compares its summed
   * edge direction against before normalizing. Below it the node keeps a zero
   * orientation hint rather than normalizing noise into an arbitrary direction.
   */
  constexpr float kCommandGraphOrientationEpsilon = 1.0e-6f;
  float ui_MinWaypointSize = 7.0f;
  float ui_MaxWaypointSize = 100.0f;
  float ui_WaypointLineScale = 1.0f;

  /**
   * Added in our engine implementation: the lines are see-through for flat, dark ground; the modern lighting's bright
   * and detailed ground washed them out.
   */
  static int ui_OrderLineStrong = 1;

  namespace
  {
    TConVar<int> gTConVar_ui_OrderLineStrong(
      "ui_OrderLineStrong",
      "Order lines (move, attack, assist) drawn less see-through: 1 while ren_Hdr is on (default), 2 always, 0 never.",
      &ui_OrderLineStrong
    );

    [[nodiscard]] bool OrderLinesStrengthened() noexcept
    {
      return ui_OrderLineStrong > 1 || (ui_OrderLineStrong == 1 && HdrRenderer::Get().Runs());
    }
  } // namespace

  /**
   * Seeds one command-graph style node with default animation/scaling lanes
   * and clears orderline/waypoint/arrowhead texture shared pointers.
   */
  UICommandGraphNode::UICommandGraphNode()
  {
    mOrderlineAnimRate = 0.1f;
    mOrderlineAspectRatio = 1.0f;
    mOrderlineColor = 0u;
    mOrderlineSelectedColor = 0u;
    mOrderlineHighlightColor = 0u;
    mOrderlineGlow = 0.0f;
    mOrderlineSelectedGlow = 0.0f;
    mOrderlineHighlightGlow = 0.0f;
    mWaypointColor = 0u;
    mWaypointSelectedColor = 0u;
    mWaypointHighlightColor = 0u;
    mWaypointScale = 1.0f;
    mWaypointSelectedScale = 1.0f;
    mWaypointHighlightScale = 1.0f;
  }

  /**
   * Releases command-graph texture shared-control lanes in arrowhead, waypoint,
   * then orderline teardown order.
   */
  UICommandGraphNode::~UICommandGraphNode()
  {
    mArrowheadTexture.reset();
    mWaypointTexture.reset();
    mOrderlineTexture.reset();
  }

  /**
   * Copies one command-graph style node payload, including shared-texture
   * control lanes for orderline/waypoint/arrowhead textures.
   */
  UICommandGraphNode* UICommandGraphNode::CopyFrom(
    const UICommandGraphNode& other
  )
  {
    mOrderlineTexture = other.mOrderlineTexture;

    mOrderlineAspectRatio = other.mOrderlineAspectRatio;
    mOrderlineAnimRate = other.mOrderlineAnimRate;
    mOrderlineColor = other.mOrderlineColor;
    mOrderlineSelectedColor = other.mOrderlineSelectedColor;
    mOrderlineHighlightColor = other.mOrderlineHighlightColor;
    mOrderlineGlow = other.mOrderlineGlow;
    mOrderlineSelectedGlow = other.mOrderlineSelectedGlow;
    mOrderlineHighlightGlow = other.mOrderlineHighlightGlow;
    mWaypointColor = other.mWaypointColor;
    mWaypointSelectedColor = other.mWaypointSelectedColor;
    mWaypointHighlightColor = other.mWaypointHighlightColor;
    mWaypointScale = other.mWaypointScale;
    mWaypointSelectedScale = other.mWaypointSelectedScale;
    mWaypointHighlightScale = other.mWaypointHighlightScale;
    mArrowheadCapOffset = other.mArrowheadCapOffset;

    mWaypointTexture = other.mWaypointTexture;

    mArrowheadTexture = other.mArrowheadTexture;

    return this;
  }

  /**
   * The three texture stores are inlined `boost::shared_ptr` assignments, `sp_counted_base::release()`. Loads
   * command-graph texture/style lanes from one Lua table entry.
   */
  void UICommandGraphNode::LoadTextures(
    LuaPlus::LuaObject rootTable,
    const char* const key,
    LuaPlus::LuaState* const state
  )
  {
    LuaPlus::LuaObject nodeTable = rootTable[key];
    if (nodeTable.IsNil()) {
      return;
    }

    LuaPlus::LuaObject inheritFrom = nodeTable["inherit_from"];
    if (!inheritFrom.IsNil()) {
      LoadTextures(LuaPlus::LuaObject(rootTable), inheritFrom.GetString(), state);
    }

    const auto hasKey = [&nodeTable](const char* const fieldName) -> bool {
      LuaPlus::LuaObject probe = nodeTable[fieldName];
      return !probe.IsNil();
    };

    if (hasKey("orderline_texture")) {
      if (CD3DDevice* const device = D3D_GetDevice(); device != nullptr) {
        if (ID3DDeviceResources* const resources = device->GetResources(); resources != nullptr) {
          LuaPlus::LuaObject textureValue = nodeTable["orderline_texture"];
          ID3DDeviceResources::TextureResourceHandle loadedTexture{};
          resources->GetTexture(loadedTexture, textureValue.GetString(), 0, true);

          mOrderlineTexture = loadedTexture;
        }
      }
    }

    if (hasKey("orderline_uv_aspect_ratio")) {
      mOrderlineAspectRatio = static_cast<float>(nodeTable["orderline_uv_aspect_ratio"].GetNumber());
    }

    if (hasKey("orderline_anim_rate")) {
      mOrderlineAnimRate = static_cast<float>(nodeTable["orderline_anim_rate"].GetNumber());
    }

    if (hasKey("orderline_color")) {
      mOrderlineColor = SCR_DecodeColor(state, nodeTable["orderline_color"]);
    }

    if (hasKey("orderline_selected_color")) {
      mOrderlineSelectedColor = SCR_DecodeColor(state, nodeTable["orderline_selected_color"]);
    }

    if (hasKey("orderline_highlight_color")) {
      mOrderlineHighlightColor = SCR_DecodeColor(state, nodeTable["orderline_highlight_color"]);
    }

    if (hasKey("orderline_glow")) {
      mOrderlineGlow = static_cast<float>(nodeTable["orderline_glow"].GetNumber());
    }

    if (hasKey("orderline_selected_glow")) {
      mOrderlineSelectedGlow = static_cast<float>(nodeTable["orderline_selected_glow"].GetNumber());
    }

    if (hasKey("orderline_highlight_glow")) {
      mOrderlineHighlightGlow = static_cast<float>(nodeTable["orderline_highlight_glow"].GetNumber());
    }

    if (hasKey("waypoint_texture")) {
      LuaPlus::LuaObject textureValue = nodeTable["waypoint_texture"];
      mWaypointTexture = CD3DBatchTexture::FromFile(textureValue.GetString(), 1u);
    }

    if (hasKey("waypoint_color")) {
      mWaypointColor = SCR_DecodeColor(state, nodeTable["waypoint_color"]);
    }

    if (hasKey("waypoint_selected_color")) {
      mWaypointSelectedColor = SCR_DecodeColor(state, nodeTable["waypoint_selected_color"]);
    }

    if (hasKey("waypoint_highlight_color")) {
      mWaypointHighlightColor = SCR_DecodeColor(state, nodeTable["waypoint_highlight_color"]);
    }

    if (hasKey("waypoint_scale")) {
      mWaypointScale = static_cast<float>(nodeTable["waypoint_scale"].GetNumber());
    }

    if (hasKey("waypoint_selected_scale")) {
      mWaypointSelectedScale = static_cast<float>(nodeTable["waypoint_selected_scale"].GetNumber());
    }

    if (hasKey("waypoint_highlight_scale")) {
      mWaypointHighlightScale = static_cast<float>(nodeTable["waypoint_highlight_scale"].GetNumber());
    }

    if (hasKey("arrowhead_cap_offset")) {
      mArrowheadCapOffset = static_cast<float>(nodeTable["arrowhead_cap_offset"].GetNumber());
    }

    if (hasKey("arrowhead_texture")) {
      LuaPlus::LuaObject textureValue = nodeTable["arrowhead_texture"];
      mArrowheadTexture = CD3DBatchTexture::FromFile(textureValue.GetString(), 1u);
    }
  }

  /**
   * It was a free function over a padded view that the map insertion then reinterpreted as this type. Each
   * edge vector has one inline slot, as the +4 capacity stores prove.
   */
  UICommandGraph::UICommandGraphDrawNode::UICommandGraphDrawNode()
    : mCommandId(-1)
    , mHelperLink()
    , mPositionSum(0.0f, 0.0f, 0.0f)
    , mWeight(0.0f)
    , mHasResolvedPosition(0u)
    , mIsChainBoundary(0u)
    , mIsVisible(1u)
    , mMeshInstance{}
    , mOrientationHint(0.0f, 0.0f, 0.0f)
    , mPreviousCentroid(0.0f, 0.0f, 0.0f)
    , mUnitCountScale(0.0f)
    , mCompletionTick(0u)
    , mLaneA()
    , mLaneB()
  {}

  /**
   * Destroys outgoing then incoming edges, releases the mesh, and unlinks
   * the helper reference through the members' normal reverse destruction.
   */
  UICommandGraph::UICommandGraphDrawNode::~UICommandGraphDrawNode() = default;

  std::size_t UICommandGraph::EdgeKeyHashCompare::operator()(
    const DrawNodePair& key
  ) noexcept
  {
    const auto fromAddress = reinterpret_cast<std::uintptr_t>(key.first);
    const auto toAddress = reinterpret_cast<std::uintptr_t>(key.second);
    const auto combined =
      static_cast<std::uint32_t>(3863u * fromAddress + 7919u * toAddress + 53849u * (fromAddress ^ toAddress));
    return fa::hash_value(static_cast<std::int32_t>(combined));
  }

  bool UICommandGraph::EdgeKeyHashCompare::operator()(
    const DrawNodePair& lhs,
    const DrawNodePair& rhs
  ) noexcept
  {
    const std::less<UICommandGraphDrawNode*> less;
    return less(lhs.first, rhs.first) || (!less(rhs.first, lhs.first) && less(lhs.second, rhs.second));
  }

  UICommandGraph::CommandGraphTreeNode* UICommandGraph::AllocateTreeSentinelNode()
  {
    auto* const node = static_cast<CommandGraphTreeNode*>(::operator new(sizeof(CommandGraphTreeNode)));
    std::memset(static_cast<void*>(node), 0, sizeof(CommandGraphTreeNode));
    node->mColorOrAllocated = 1u;
    node->mIsSentinel = 0u;
    return node;
  }

  void UICommandGraph::InitTree(
    CommandGraphTree& tree
  )
  {
    tree.mAllocProxy = nullptr;
    tree.mHead = AllocateTreeSentinelNode();
    tree.mHead->mIsSentinel = 1u;
    tree.mHead->mLeft = tree.mHead;
    tree.mHead->mParent = tree.mHead;
    tree.mHead->mRight = tree.mHead;
    tree.mSize = 0u;
  }

  void UICommandGraph::ReleaseCommandGraphTreeBucket(
    CommandGraphTreeBucket& bucket
  ) noexcept
  {
    if (bucket.mEdges.data() != nullptr) {
      ::operator delete(bucket.mEdges.data());
    }
    bucket.mEdges.release_storage_without_free();
    bucket.mTexture.reset();
  }

  void UICommandGraph::DestroyCommandGraphTreeSubtree(
    CommandGraphTreeNode* const sentinelHead,
    CommandGraphTreeNode* node
  )
  {
    if (node == nullptr || node == sentinelHead || node->mIsSentinel != 0u) {
      return;
    }

    DestroyCommandGraphTreeSubtree(sentinelHead, node->mRight);
    CommandGraphTreeNode* const left = node->mLeft;
    ReleaseCommandGraphTreeBucket(node->mBucket);
    ::operator delete(node);
    DestroyCommandGraphTreeSubtree(sentinelHead, left);
  }

  /**
   * Destroys command-graph runtime tree nodes rooted at `mHead->mParent`, releasing each node's bucket resources first,
   * then releases the head sentinel and clears head/size lanes.
   */
  void UICommandGraph::DestroyTree(
    CommandGraphTree& tree
  )
  {
    if (tree.mHead) {
      DestroyCommandGraphTreeSubtree(tree.mHead, tree.mHead->mParent);
      ::operator delete(tree.mHead);
    }

    tree.mHead = nullptr;
    tree.mSize = 0u;
    tree.mAllocProxy = nullptr;
  }
  namespace
  {

    /**
     * Forward declarations: reopens the same file-scope anonymous namespace that defines these two sentinel-headed
     * RB-tree walkers further below, so `AttachCommandGraphNodeUnique`/`AttachCommandGraphNodeHinted` below.
     */
    template <typename TNode>
    [[nodiscard]] bool IsSentinelNode(const TNode* node);
    template <typename TNode>
    [[nodiscard]] TNode* NextTreeNode(TNode* node);
    template <typename TNode>
    [[nodiscard]] TNode* PrevTreeNode(TNode* node);
  } // namespace

  namespace
  {
    /**
     * The bucket tree's key order: by the texture's control block, and what
     * `owner_before` compares.
     */
    [[nodiscard]] bool TextureOwnerBefore(
      const std::shared_ptr<ID3DTextureSheet>& lhs,
      const std::shared_ptr<ID3DTextureSheet>& rhs
    ) noexcept
    {
      return lhs.owner_before(rhs);
    }
  } // namespace

  /**
   * doc comment.
   */
  UICommandGraph::CommandGraphTreeBucket* UICommandGraph::InitCommandGraphTreeBucketValue(
    CommandGraphTreeBucket* const destination,
    const std::shared_ptr<ID3DTextureSheet>& texture
  )
  {
    ::new (static_cast<void*>(destination)) CommandGraphTreeBucket();
    destination->mTexture = texture;
    return destination;
  }

  void UICommandGraph::PivotCommandGraphTreeLeft(
    CommandGraphTree& tree,
    CommandGraphTreeNode* const n
  ) noexcept
  {
    CommandGraphTreeNode* const pivot = n->mRight;
    n->mRight = pivot->mLeft;
    if (pivot->mLeft->mIsSentinel == 0u) {
      pivot->mLeft->mParent = n;
    }
    pivot->mParent = n->mParent;

    if (n == tree.mHead->mParent) {
      tree.mHead->mParent = pivot;
    } else if (n == n->mParent->mLeft) {
      n->mParent->mLeft = pivot;
    } else {
      n->mParent->mRight = pivot;
    }

    pivot->mLeft = n;
    n->mParent = pivot;
  }

  void UICommandGraph::PivotCommandGraphTreeRight(
    CommandGraphTree& tree,
    CommandGraphTreeNode* const n
  ) noexcept
  {
    CommandGraphTreeNode* const pivot = n->mLeft;
    n->mLeft = pivot->mRight;
    if (pivot->mRight->mIsSentinel == 0u) {
      pivot->mRight->mParent = n;
    }
    pivot->mParent = n->mParent;

    if (n == tree.mHead->mParent) {
      tree.mHead->mParent = pivot;
    } else if (n == n->mParent->mRight) {
      n->mParent->mRight = pivot;
    } else {
      n->mParent->mLeft = pivot;
    }

    pivot->mRight = n;
    n->mParent = pivot;
  }

  /**
   * doc comment. `0xAAAAAA9u` is this map's own `max_size() - 1u` bound for its 0x18-byte
   * `pair<shared_ptr<ID3DTextureSheet>, vector<CommandGraphEdge*>>` value_type (`0xFFFFFFFF / 0x18 - 1 == 0xAAAAAA9`).
   */
  UICommandGraph::CommandGraphTreeNode* UICommandGraph::AttachCommandGraphNodeAt(
    CommandGraphTree& tree,
    const bool addLeft,
    CommandGraphTreeNode* const where,
    const std::shared_ptr<ID3DTextureSheet>& texture
  )
  {
    if (0xAAAAAA9u <= tree.mSize) {
      EngineThrowContainerTooLong("map/set<T> overlong");
    }

    auto* const fresh = static_cast<CommandGraphTreeNode*>(::operator new(sizeof(CommandGraphTreeNode)));
    fresh->mLeft = tree.mHead;
    fresh->mParent = tree.mHead;
    fresh->mRight = tree.mHead;
    fresh->mColorOrAllocated = 0u; // kRbRed
    fresh->mIsSentinel = 0u;
    try {
      InitCommandGraphTreeBucketValue(&fresh->mBucket, texture);
    } catch (...) {
      ::operator delete(fresh);
      throw;
    }

    ++tree.mSize;
    if (where == tree.mHead) {
      tree.mHead->mParent = fresh;
      tree.mHead->mLeft = fresh;
      tree.mHead->mRight = fresh;
    } else if (addLeft) {
      where->mLeft = fresh;
      if (where == tree.mHead->mLeft) {
        tree.mHead->mLeft = fresh;
      }
    } else {
      where->mRight = fresh;
      if (where == tree.mHead->mRight) {
        tree.mHead->mRight = fresh;
      }
    }
    fresh->mParent = where;

    for (CommandGraphTreeNode* n = fresh; n->mParent->mColorOrAllocated == 0u;) {
      CommandGraphTreeNode* const parent = n->mParent;
      CommandGraphTreeNode* const grand = parent->mParent;

      if (parent == grand->mLeft) {
        CommandGraphTreeNode* const uncle = grand->mRight;
        if (uncle->mColorOrAllocated == 0u) {
          parent->mColorOrAllocated = 1u;
          uncle->mColorOrAllocated = 1u;
          grand->mColorOrAllocated = 0u;
          n = grand;
        } else {
          if (n == parent->mRight) {
            n = parent;
            PivotCommandGraphTreeLeft(tree, n);
          }
          n->mParent->mColorOrAllocated = 1u;
          n->mParent->mParent->mColorOrAllocated = 0u;
          PivotCommandGraphTreeRight(tree, n->mParent->mParent);
        }
      } else {
        CommandGraphTreeNode* const uncle = grand->mLeft;
        if (uncle->mColorOrAllocated == 0u) {
          parent->mColorOrAllocated = 1u;
          uncle->mColorOrAllocated = 1u;
          grand->mColorOrAllocated = 0u;
          n = grand;
        } else {
          if (n == parent->mLeft) {
            n = parent;
            PivotCommandGraphTreeRight(tree, n);
          }
          n->mParent->mColorOrAllocated = 1u;
          n->mParent->mParent->mColorOrAllocated = 0u;
          PivotCommandGraphTreeLeft(tree, n->mParent->mParent);
        }
      }
    }

    tree.mHead->mParent->mColorOrAllocated = 1u; // root()->color = black
    return fresh;
  }

  /**
   * doc comment.
   */
  UICommandGraph::CommandGraphTreeNode* UICommandGraph::AttachCommandGraphNodeUnique(
    CommandGraphTree& tree,
    const std::shared_ptr<ID3DTextureSheet>& texture
  )
  {
    CommandGraphTreeNode* where = tree.mHead;
    bool addLeft = true;
    for (CommandGraphTreeNode* node = tree.mHead->mParent; node->mIsSentinel == 0u;) {
      where = node;
      addLeft = TextureOwnerBefore(texture, node->mBucket.mTexture);
      node = addLeft ? node->mLeft : node->mRight;
    }

    CommandGraphTreeNode* probe = where;
    if (addLeft) {
      if (where == tree.mHead->mLeft) {
        return AttachCommandGraphNodeAt(tree, true, where, texture);
      }
      probe = PrevTreeNode(where);
    }

    if (TextureOwnerBefore(probe->mBucket.mTexture, texture)) {
      return AttachCommandGraphNodeAt(tree, addLeft, where, texture);
    }
    return probe;
  }

  /**
   * doc comment.
   */
  UICommandGraph::CommandGraphTreeNode* UICommandGraph::AttachCommandGraphNodeHinted(
    CommandGraphTree& tree,
    CommandGraphTreeNode* const hint,
    const std::shared_ptr<ID3DTextureSheet>& texture
  )
  {
    if (tree.mSize == 0u) {
      return AttachCommandGraphNodeAt(tree, true, tree.mHead, texture);
    }

    if (hint == tree.mHead->mLeft) {
      if (TextureOwnerBefore(texture, hint->mBucket.mTexture)) {
        return AttachCommandGraphNodeAt(tree, true, hint, texture);
      }
    } else if (hint->mIsSentinel != 0u) {
      CommandGraphTreeNode* const rightmost = tree.mHead->mRight;
      if (TextureOwnerBefore(rightmost->mBucket.mTexture, texture)) {
        return AttachCommandGraphNodeAt(tree, false, rightmost, texture);
      }
    } else if (TextureOwnerBefore(texture, hint->mBucket.mTexture)) {
      CommandGraphTreeNode* const before = PrevTreeNode(hint);
      if (TextureOwnerBefore(before->mBucket.mTexture, texture)) {
        return (before->mRight->mIsSentinel != 0u) ? AttachCommandGraphNodeAt(tree, false, before, texture)
                                                   : AttachCommandGraphNodeAt(tree, true, hint, texture);
      }
    } else if (TextureOwnerBefore(hint->mBucket.mTexture, texture)) {
      CommandGraphTreeNode* const after = NextTreeNode(hint);
      if (after->mIsSentinel != 0u || TextureOwnerBefore(texture, after->mBucket.mTexture)) {
        return (hint->mRight->mIsSentinel != 0u) ? AttachCommandGraphNodeAt(tree, false, hint, texture)
                                                 : AttachCommandGraphNodeAt(tree, true, after, texture);
      }
    }

    return AttachCommandGraphNodeUnique(tree, texture);
  }

  /**
   * doc comment.
   */
  fa::vector<UICommandGraph::CommandGraphEdge*>& UICommandGraph::FindOrInsertCommandGraphBucket(
    CommandGraphTree& tree,
    const std::shared_ptr<ID3DTextureSheet>& texture
  )
  {
    CommandGraphTreeNode* candidate = tree.mHead;
    for (CommandGraphTreeNode* node = tree.mHead->mParent; node->mIsSentinel == 0u;) {
      if (!TextureOwnerBefore(node->mBucket.mTexture, texture)) {
        candidate = node;
        node = node->mLeft;
      } else {
        node = node->mRight;
      }
    }

    if (candidate != tree.mHead && !(TextureOwnerBefore(texture, candidate->mBucket.mTexture))) {
      return candidate->mBucket.mEdges;
    }

    CommandGraphTreeNode* const inserted = AttachCommandGraphNodeHinted(tree, candidate, texture);
    return inserted->mBucket.mEdges;
  }

  void UICommandGraph::OnCommandGraphShow(
    LuaPlus::LuaState* const state,
    const bool visible
  )
  {
    try {
      const LuaPlus::LuaObject commandGraph = SCR_Import(state, "/lua/ui/game/commandgraph.lua");
      const LuaPlus::LuaFunction<> onShow{commandGraph["OnCommandGraphShow"]};
      onShow.Call_Bool(visible);
    } catch (const std::exception& error) {
      scfa::Warnf("Failed running '/lua/ui/game/commandgraph.lua:OnCommandGraphShow': %s", error.what());
    }
  }

  /**
   * Imports `/lua/ui/game/commandgraphparams.lua` on the UI Lua state, builds one node from its `default` entry, then
   * gives every command type its own node: the default is copied in first.
   */
  void UICommandGraph::LoadPathParams()
  {
    LuaPlus::LuaState* const state = g_UIManager != nullptr ? g_UIManager->mLuaState : nullptr;
    const LuaPlus::LuaObject module = SCR_Import(state, "/lua/ui/game/commandgraphparams.lua");
    if (module.IsNil()) {
      return;
    }

    const LuaPlus::LuaObject params = module["CommandGraphParams"];
    if (!params.IsTable()) {
      return;
    }

    UICommandGraphNode defaults{};
    defaults.LoadTextures(params, "default", state);

    for (std::int32_t index = 0; index < static_cast<std::int32_t>(std::size(mNodes)); ++index) {
      (void)mNodes[index].CopyFrom(defaults);

      auto commandType = static_cast<EUnitCommandType>(index);
      scfa::RRef commandTypeRef{};
      commandTypeRef = scfa::MakeRRef<moho::EUnitCommandType>(&commandType);

      // The reflected type is always the EUnitCommandType enum descriptor.
      const auto* const enumType = static_cast<const scfa::REnumType*>(commandTypeRef.mType);
      const fa::string lexicalName = commandTypeRef.GetLexical();
      const fa::string key = scfa::STR_Printf("%s%s", enumType->mPrefix, lexicalName.c_str());

      mNodes[index].LoadTextures(params, key.c_str(), state);
    }
  }

  /**
   * Imports `/lua/ui/game/commandwaypoint.lua` on the UI Lua state and copies its `CommandWaypointParams` table into
   * the seven command-waypoint globals.
   */
  void UICommandGraph::LoadWaypointParams()
  {
    LuaPlus::LuaState* const state = g_UIManager != nullptr ? g_UIManager->mLuaState : nullptr;
    const LuaPlus::LuaObject module = SCR_Import(state, "/lua/ui/game/commandwaypoint.lua");
    if (module.IsNil()) {
      return;
    }

    const LuaPlus::LuaObject params = module["CommandWaypointParams"];
    if (!params.IsTable()) {
      return;
    }

    if (!params["ui_CurveSegments"].IsNil()) {
      ui_CurveSegments = static_cast<std::int32_t>(params["ui_CurveSegments"].GetNumber());
    }
    if (!params["ui_CurveSmoothness"].IsNil()) {
      ui_CurveSmoothness = static_cast<float>(params["ui_CurveSmoothness"].GetNumber());
    }
    if (!params["ui_PathSmoothness"].IsNil()) {
      ui_PathSmoothness = static_cast<float>(params["ui_PathSmoothness"].GetNumber());
    }
    if (!params["ui_CommandGraphMaxNodeUnits"].IsNil()) {
      ui_CommandGraphMaxNodeUnits = static_cast<std::int32_t>(params["ui_CommandGraphMaxNodeUnits"].GetNumber());
    }
    if (!params["ui_MinWaypointSize"].IsNil()) {
      ui_MinWaypointSize = static_cast<float>(params["ui_MinWaypointSize"].GetNumber());
    }
    if (!params["ui_MaxWaypointSize"].IsNil()) {
      ui_MaxWaypointSize = static_cast<float>(params["ui_MaxWaypointSize"].GetNumber());
    }
    if (!params["ui_WaypointLineScale"].IsNil()) {
      ui_WaypointLineScale = static_cast<float>(params["ui_WaypointLineScale"].GetNumber());
    }

    // There is no `ui_CommandClickScale` variable, so whichever of the two keys
    // the Lua table defines last wins the line scale, as in the original game.
    if (!params["ui_CommandClickScale"].IsNil()) {
      ui_WaypointLineScale = static_cast<float>(params["ui_CommandClickScale"].GetNumber());
    }
  }

  /**
   * see the header.
   */
  void UICommandGraph::CreateBuildPreviewMesh(
    UICommandGraphDrawNode& drawNode,
    UICommandGraph& graph
  )
  {
    constexpr std::int32_t kPreviewCreateColor = static_cast<std::int32_t>(0xFF00FF00u);
    constexpr std::int32_t kPreviewTranslucentGreen = static_cast<std::int32_t>(0xD800D800u);

    // Already has its ghost - the mesh outlives the rebuild that made it.
    if (drawNode.mMeshInstance != nullptr) {
      return;
    }

    auto* const helper = drawNode.mHelperLink.GetObjectPtr();
    if (helper == nullptr) {
      return;
    }

    // Only a queued mobile build produces a unit to preview; every other order
    // type draws with waypoint markers and orderlines alone.
    if (ResolveCommandIssueHelperCommandType(*helper) != EUnitCommandType::UNITCOMMAND_BuildMobile) {
      return;
    }

    const REntityBlueprint* const entityBlueprint = helper->mConstantData.blueprint;
    if (entityBlueprint == nullptr) {
      return;
    }

    const RUnitBlueprint* const unitBlueprint = entityBlueprint->IsUnitBlueprint();
    if (unitBlueprint == nullptr) {
      return;
    }

    RMeshBlueprint* const meshBlueprint =
      graph.mSession->mRules->GetMeshBlueprint(unitBlueprint->Display.MeshBlueprint);
    if (meshBlueprint == nullptr || meshBlueprint->mLods.begin() == meshBlueprint->mLods.end()) {
      return;
    }

    const float uniformScale = unitBlueprint->Display.UniformScale;
    const moho::math::Vector3f previewScale{uniformScale, uniformScale, uniformScale};

    const RMeshBlueprintLOD* const lod = meshBlueprint->mLods.begin();

    // The ghost keeps the LOD's real albedo/normals/specular maps but swaps the
    // shader for "UnitPlace"; the lookup and secondary slots stay empty. This
    // is why the six-string Create overload is called directly instead of the
    // `Create(const RMeshBlueprintLOD&, ...)` one, which would carry
    // `lod->mShaderName` through.
    const fa::string shaderName("UnitPlace");
    const fa::string emptyLookupName;
    const fa::string emptySecondaryName;
    const std::shared_ptr<MeshMaterial> material = MeshMaterial::Create(
      shaderName, lod->mAlbedoName, lod->mNormalsName, lod->mSpecularName, emptyLookupName, emptySecondaryName, nullptr
    );

    MeshInstance* const meshInstance = MeshRenderer::GetInstance()->CreateMeshInstance(
      graph.mSession->mGameTick, kPreviewCreateColor, meshBlueprint, previewScale, false, material
    );

    if (meshInstance == nullptr) {
      return; // its model can't be loaded
    }

    drawNode.mMeshInstance.reset(meshInstance);
    drawNode.mMeshInstance->color = kPreviewTranslucentGreen;

    VTransform stance{moho::math::Vector3f{0.0f, 0.0f, 0.0f}, moho::math::Quaternionf{1.0f, 0.0f, 0.0f, 0.0f}};
    const float invWeight = 1.0f / drawNode.mWeight;
    stance.pos_ = moho::math::Vector3f{
      drawNode.mPositionSum.x * invWeight, drawNode.mPositionSum.y * invWeight, drawNode.mPositionSum.z * invWeight
    };

    // Same transform as both start and end: the placement ghost snaps to the
    // order's position rather than interpolating toward it.
    drawNode.mMeshInstance->SetStance(stance, stance);
  }

  /**
   * see the header.
   */
  void UICommandGraph::CreateMeshes()
  {
    UpdatePreOrderBuildMeshes();

    // Re-pointing first, and rebuilding when a helper changed, keeps every edge on a live helper. A released
    // helper's link is already empty, so its node is skipped here, and the beat that released it marked the graph
    // for a rebuild; the re-point catches a helper replaced or renumbered under the same id.
    bool helperChanged = false;
    for (auto& entry : mMapAB0) {
      UICommandGraphDrawNode& drawNode = entry.second;

      // Commands retire and are re-issued between frames while their draw node
      // survives, so a node that is currently chained to *some* helper is
      // re-pointed at whichever helper owns its command id right now. A node
      // with no chain membership at all is left alone - it never had an owner
      // and the rebuild pass is what gives it one.
      if (drawNode.mHelperLink.HasValue()) {
        UserCommandIssueHelper* const previous = drawNode.mHelperLink.GetObjectPtr();
        drawNode.mHelperLink.ResetFromObject(FindCommandIssueHelperInSession(mSession, drawNode.mCommandId));
        helperChanged |= drawNode.mHelperLink.GetObjectPtr() != previous;
      }
    }

    bool rebuilt = false;
    if (mNeedsRebuild != 0u || helperChanged) {
      mNeedsRebuild = 0u;
      RebuildCommandQueueNodes();
      RecomputeAllDrawNodeOrientations();
      rebuilt = true;
    }

    for (auto& entry : mMapAB0) {
      UICommandGraphDrawNode& drawNode = entry.second;

      // First time this node resolves to a live command, seed its anchor from
      // the command's own history. `mWeight` becomes 1 because this table keys
      // one node per command - the centroid is that single position, unlike the
      // queue-head table where the weight counts the units sharing the queue.
      if (drawNode.mHelperLink.HasValue() && drawNode.mHasResolvedPosition == 0u) {
        drawNode.mPositionSum = ResolveCommandGraphAnchorWorldPosition(*drawNode.mHelperLink.GetObjectPtr());
        drawNode.mWeight = 1.0f;
      }
    }

    if (rebuilt) {
      for (auto& entry : mMapAB0) {
        ResolveDrawNodeCompletionTick(entry.second);
      }

      for (auto& entry : mMapAB0) {
        CreateBuildPreviewMesh(entry.second, *this);
      }
    }

    if (ui_PathPreview) {
      CON_Executef("path_GeneratePreview %s", MAUI_KeyIsDown(MKEY_SHIFT) ? "end" : "start");
    }
  }

  /**
   * Travel time in game ticks along one orderline: the distance between the two endpoint centroids divided by the
   * slowest speed among the units the command targets (air units use `Air.MaxAirspeed`, everything else.
   */
  [[nodiscard]] std::int32_t EstimateEdgeTravelTicks(const UICommandGraph::CommandGraphEdge& edge);

  /**
   * see the header.
   */
  void UICommandGraph::RebuildCommandQueueNodes()
  {
    PrepareForRebuild();

    // Heap-backed on purpose, like every other `Collect` site - see the note in
    // `DoBeat` for the full reasoning. An inline `FastVectorN` therefore hands
    // `operator delete` a stack address the first time more than 100 units are
    // on screen - observed as push_back -> PushBack -> Reserve -> FreeElements
    // -> free faulting while the Shift command graph rebuilt its nodes.
    scfa::fastvector<UserEntity*> entities;
    (void)mSession->GetEntitySpatialDbStorage()->Collect(entities, ENTITYTYPE_Unit);

    for (UserEntity* const entity : entities) {
      if (entity == nullptr) {
        continue;
      }

      // Wall segments, walls and other decorative units never contribute an
      // order line even when they carry a queue.
      if (entity->IsInCategory(fa::string{"INSIGNIFICANTUNIT", 17u})) {
        continue;
      }

      AddCommandQueueToCommandGraph(*entity, *this, entity->GetCommandQueue());

      // A stationary factory's build queue is a second, separate order chain -
      // mobile factories (engineers, hives) carry theirs on the normal queue
      // above and must not be folded in twice.
      const bool isFactory = entity->IsInCategory(fa::string{"FACTORY", 7u});
      const bool isMobileFactory = isFactory && entity->IsInCategory(fa::string{"MOBILE", 6u});
      if (isFactory && !isMobileFactory) {
        AddCommandQueueToCommandGraph(*entity, *this, entity->GetFactoryCommandQueue());
      }
    }
  }

  /**
   * see the header.
   */
  void UICommandGraph::ResolveDrawNodeCompletionTick(
    UICommandGraphDrawNode& drawNode
  )
  {
    // Non-zero means "already solved this pass". Seeding it with the current
    // tick before recursing is what makes a cyclic order graph terminate: a
    // node reached again while it is still being solved returns immediately.
    if (drawNode.mCompletionTick != 0u) {
      return;
    }

    drawNode.mCompletionTick = static_cast<std::uint32_t>(mSession->mGameTick);

    std::uint32_t startTick = static_cast<std::uint32_t>(mSession->mGameTick);
    const std::int32_t incomingCount = static_cast<std::int32_t>(drawNode.mLaneA.Size());
    for (std::int32_t index = 0; index < incomingCount; ++index) {
      auto* const edge = drawNode.mLaneA[static_cast<std::size_t>(index)];
      UICommandGraphDrawNode* const predecessor = edge->mFromNode;
      if (predecessor != nullptr) {
        ResolveDrawNodeCompletionTick(*predecessor);
        const std::uint32_t readyTick =
          predecessor->mCompletionTick + static_cast<std::uint32_t>(EstimateEdgeTravelTicks(*edge));
        if (startTick < readyTick) {
          startTick = readyTick;
        }
      }
    }

    const std::uint32_t finishTick = startTick + static_cast<std::uint32_t>(EstimateDrawNodeWorkTicks(*this, drawNode));

    // The already-stored tick winning means this order costs nothing and has no
    // unfinished predecessor.
    if (drawNode.mCompletionTick >= finishTick) {
      drawNode.mCompletionTick = drawNode.mCompletionTick - 1u;
    } else {
      drawNode.mCompletionTick = finishTick;
    }
  }

  /**
   * see the header.
   */
  void UICommandGraph::PrepareForRebuild()
  {
    mMapC.clear();

    // Texture-keyed orderline tree: free every bucket, then re-empty the
    // sentinel in place. Unlike `DestroyTree` the head survives - the rebuild
    // pass immediately refills the tree through it.
    DestroyCommandGraphTreeSubtree(mCommandGraphTree.mHead, mCommandGraphTree.mHead->mParent);
    mCommandGraphTree.mHead->mParent = mCommandGraphTree.mHead;
    mCommandGraphTree.mSize = 0u;
    mCommandGraphTree.mHead->mLeft = mCommandGraphTree.mHead;
    mCommandGraphTree.mHead->mRight = mCommandGraphTree.mHead;

    // A draw node lives as long as its order: one whose order is gone, or has a new helper, goes here with its ghost
    // mesh, which otherwise stood over the finished building. The others keep all but the edge lanes they own, dropped
    // back to inline storage so the common single-edge case never re-allocates.
    for (auto it = mMapAB0.begin(); it != mMapAB0.end();) {
      if (it->second.mHelperLink.GetObjectPtr() != it->first) {
        it = mMapAB0.erase(it);
        continue;
      }
      it->second.mLaneA.ResetStorageToInline();
      it->second.mLaneB.ResetStorageToInline();
      ++it;
    }

    // Queue-head nodes additionally lose their accumulated centroid: the
    // rebuild re-adds one weighted position per unit sharing the queue, so
    // leaving the old sum in place would double-count every frame.
    for (auto& entry : mMapAB1) {
      entry.second.mLaneA.ResetStorageToInline();
      entry.second.mLaneB.ResetStorageToInline();
      entry.second.mPositionSum = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
      entry.second.mWeight = 0.0f;
    }
  }

  /**
   * see the header.
   */
  void UICommandGraph::RecomputeAllDrawNodeOrientations()
  {
    for (auto& entry : mMapAB1) {
      RecomputeDrawNodeOrientation(entry.second);
    }

    for (auto& entry : mMapAB0) {
      RecomputeDrawNodeOrientation(entry.second);
    }
  }
  namespace
  {
    /**
     * One lane's contribution to a draw node's orderline tangent.
     *
     * Both lanes accumulate the same way - the only differences are which
     * endpoint of each edge is the "far" one and which distribution field
     * records the ribbon offset - so the shared mechanic is lifted here rather
     * than written twice. `lengthSquared` is supplied by the caller because the
     * three squares are summed in a different component order per lane and
     * float addition is not associative.
     */
    struct DrawNodeOrientationAccumulator
    {
      moho::math::Vector3f mDirectionSum{0.0f, 0.0f, 0.0f};
      std::int32_t mUnitTotal = 0;
    };

    /**
     * The node's centroid: draw nodes accumulate a position *sum* plus a weight
     * so several units sharing one queue average into a single anchor.
     */
    [[nodiscard]] moho::math::Vector3f DrawNodeCentroid(
      const moho::UICommandGraph::UICommandGraphDrawNode& drawNode
    ) noexcept
    {
      const float inverseWeight = 1.0f / drawNode.mWeight;
      return moho::math::Vector3f{
        drawNode.mPositionSum.x * inverseWeight,
        drawNode.mPositionSum.y * inverseWeight,
        drawNode.mPositionSum.z * inverseWeight
      };
    }

    /**
     * Where one edge sits across its lane's ribbon bundle, in [-0.5, +0.5].
     */
    [[nodiscard]] float LaneBundleDistribution(
      const std::int32_t index,
      const float laneSpan
    ) noexcept
    {
      const float divisor = (laneSpan < 1.0f) ? 1.0f : laneSpan;
      return (static_cast<float>(index) / divisor) - 0.5f;
    }
  } // namespace

  /**
   * see the header.
   */
  void UICommandGraph::RecomputeDrawNodeOrientation(
    UICommandGraphDrawNode& drawNode
  )
  {
    const std::int32_t maxNodeUnits = ui_CommandGraphMaxNodeUnits;
    const moho::math::Vector3f centroid = DrawNodeCentroid(drawNode);

    // Lane A holds the edges this node is the *destination* of, so the far
    // endpoint is each edge's `mFromNode` and the direction points inbound.
    DrawNodeOrientationAccumulator laneA{};
    {
      const std::int32_t count = static_cast<std::int32_t>(drawNode.mLaneA.Size());
      const float laneSpan = static_cast<float>(count) - 1.0f;
      for (std::int32_t index = 0; index < count; ++index) {
        auto* const edge = drawNode.mLaneA[static_cast<std::size_t>(index)];
        const moho::math::Vector3f farCentroid = DrawNodeCentroid(*edge->mFromNode);

        float dx = centroid.x - farCentroid.x;
        float dy = centroid.y - farCentroid.y;
        float dz = centroid.z - farCentroid.z;

        const std::int32_t edgeUnits = (static_cast<std::int32_t>(edge->mTouchCount) >= maxNodeUnits)
          ? maxNodeUnits
          : static_cast<std::int32_t>(edge->mTouchCount);

        const float lengthSquared = ((dx * dx) + (dy * dy)) + (dz * dz);
        if (lengthSquared > 0.0f) {
          const float scale = static_cast<float>(edgeUnits) / std::sqrt(lengthSquared);
          dx = dx * scale;
          dy = dy * scale;
          dz = scale * dz;
        }

        laneA.mDirectionSum.x += dx;
        laneA.mDirectionSum.y += dy;
        laneA.mDirectionSum.z += dz;
        laneA.mUnitTotal += edgeUnits;

        edge->mLaneADistribution = LaneBundleDistribution(index, laneSpan);
      }
    }

    // Lane B holds the edges leaving this node, so the far endpoint is each
    // edge's `mToNode` and the direction points outbound.
    DrawNodeOrientationAccumulator laneB{};
    {
      const std::int32_t count = static_cast<std::int32_t>(drawNode.mLaneB.Size());
      const float laneSpan = static_cast<float>(count) - 1.0f;
      for (std::int32_t index = 0; index < count; ++index) {
        auto* const edge = drawNode.mLaneB[static_cast<std::size_t>(index)];
        const moho::math::Vector3f farCentroid = DrawNodeCentroid(*edge->mToNode);

        float dx = farCentroid.x - centroid.x;
        float dy = farCentroid.y - centroid.y;
        float dz = farCentroid.z - centroid.z;

        const std::int32_t edgeUnits = (static_cast<std::int32_t>(edge->mTouchCount) >= maxNodeUnits)
          ? maxNodeUnits
          : static_cast<std::int32_t>(edge->mTouchCount);

        // Component order differs from lane A's sum above.
        const float lengthSquared = ((dz * dz) + (dy * dy)) + (dx * dx);
        if (lengthSquared > 0.0f) {
          const float scale = static_cast<float>(edgeUnits) / std::sqrt(lengthSquared);
          dx = dx * scale;
          dy = dy * scale;
          dz = scale * dz;
        }

        laneB.mDirectionSum.x += dx;
        laneB.mDirectionSum.y += dy;
        laneB.mDirectionSum.z += dz;
        laneB.mUnitTotal += edgeUnits;

        edge->mLaneBDistribution = LaneBundleDistribution(index, laneSpan);
      }
    }

    const float totalX = laneB.mDirectionSum.x + laneA.mDirectionSum.x;
    const float totalY = laneB.mDirectionSum.y + laneA.mDirectionSum.y;
    const float totalZ = laneB.mDirectionSum.z + laneA.mDirectionSum.z;

    const float length = std::sqrt(((totalZ * totalZ) + (totalY * totalY)) + (totalX * totalX));
    if (length <= kCommandGraphOrientationEpsilon) {
      drawNode.mOrientationHint = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
    } else {
      const float inverseLength = 1.0f / length;
      drawNode.mOrientationHint =
        moho::math::Vector3f{totalX * inverseLength, totalY * inverseLength, totalZ * inverseLength};
    }

    const std::int32_t busierLaneUnits = (laneA.mUnitTotal < laneB.mUnitTotal) ? laneB.mUnitTotal : laneA.mUnitTotal;
    drawNode.mUnitCountScale = std::sqrt(static_cast<float>(busierLaneUnits));
  }

  /**
   * see the header.
   */
  UICommandGraph::ECommandNodeHighlightState UICommandGraph::ResolveDrawNodeHighlightState(
    const UICommandGraphDrawNode& drawNode
  ) const
  {
    auto* const ownerHelper = drawNode.mHelperLink.GetObjectPtr();
    if (ownerHelper == nullptr) {
      return ECommandNodeHighlightState::Normal;
    }

    if (UserEntity* const hoveredEntity = mSession->GetHoveredUserEntity(); hoveredEntity != nullptr) {
      if (UserUnit* const hoveredUnit = hoveredEntity->IsUserUnit(); hoveredUnit != nullptr) {
        WeakSet<UserUnit>* const cursorEntities = ResolveCommandIssueCursorEntities(*ownerHelper);
        if (cursorEntities->Find(hoveredUnit) != cursorEntities->end()) {
          return ECommandNodeHighlightState::Highlighted;
        }
      }
    }

    if (ownerHelper->mConstantData.cmd == mSession->GetCursorInfo().mIsDragger) {
      return ECommandNodeHighlightState::Highlighted;
    }

    if (DrawNodeSharesLiveEntityWithSelection(drawNode)) {
      return ECommandNodeHighlightState::Selected;
    }

    return ECommandNodeHighlightState::Normal;
  }
  namespace
  {
    /**
     * Whether a unit set and an entity set share a live member. Both are ordered by address, so it walks them together:
     * the lower front steps, an equal pair is a hit, and either set running out is a miss.
     */
    [[nodiscard]] bool SharesALiveEntity(
      const WeakSet<UserEntity>& entities,
      const WeakSet<UserUnit>& units
    )
    {
      auto entity = entities.begin();
      if (entity == entities.end()) {
        return false;
      }
      auto unit = units.begin();
      if (unit == units.end()) {
        return false;
      }

      for (;;) {
        UserEntity* const left = *entity;
        UserEntity* const right = *unit;
        if (left < right) {
          if (++entity == entities.end()) {
            return false;
          }
        } else if (right < left) {
          if (++unit == units.end()) {
            return false;
          }
        } else {
          return true;
        }
      }
    }
  } // namespace

  /**
   * Reports whether the draw node's command is aimed at anything the player currently has selected. See the declaration
   * for why the null-helper guard is repeated here.
   */
  bool UICommandGraph::DrawNodeSharesLiveEntityWithSelection(
    const UICommandGraphDrawNode& drawNode
  ) const
  {
    auto* const ownerHelper = drawNode.mHelperLink.GetObjectPtr();
    if (ownerHelper == nullptr) {
      return false;
    }

    return SharesALiveEntity(mSession->GetSelection(), *ResolveCommandIssueCursorEntities(*ownerHelper));
  }

  /**
   * Draws one command node's waypoint marker: a flat quad centered on the node's averaged position, colored/scaled by
   * `ResolveDrawNodeHighlightState`.
   */
  void UICommandGraph::DrawWaypointMarker(
    const GeomCamera3& camera,
    CD3DPrimBatcher& batcher,
    UICommandGraphDrawNode& drawNode
  ) const
  {
    auto* const helper = drawNode.mHelperLink.GetObjectPtr();
    if (helper == nullptr) {
      return;
    }

    const auto commandType = ResolveCommandIssueHelperCommandType(*helper);
    const CommandGraphNode& node = mNodes[static_cast<std::size_t>(commandType)];

    std::shared_ptr<CD3DBatchTexture> texture = node.mWaypointTexture;

    std::uint32_t color = 0;
    float styleScale = 0.0f;
    switch (ResolveDrawNodeHighlightState(drawNode)) {
    case ECommandNodeHighlightState::Normal:
      color = node.mWaypointColor;
      styleScale = node.mWaypointScale;
      break;
    case ECommandNodeHighlightState::Highlighted:
      color = node.mWaypointHighlightColor;
      styleScale = node.mWaypointHighlightScale;
      break;
    case ECommandNodeHighlightState::Selected:
      color = node.mWaypointSelectedColor;
      styleScale = node.mWaypointSelectedScale;
      break;
    }

    if (!texture) {
      texture = CD3DBatchTexture::FromSolidColor(0xFF30F030u);
    }

    const float invWeight = 1.0f / drawNode.mWeight;
    const moho::math::Vector3f avg{
      drawNode.mPositionSum.x * invWeight, drawNode.mPositionSum.y * invWeight, drawNode.mPositionSum.z * invWeight
    };

    const float depthW = camera.viewport.ProjectViewportWidthRow2(avg);

    // The clamp is in SCREEN units, the quad is in world units. Without that
    // second multiply the marker was drawn at its pixel size in world units, so
    // the minimum clamp alone made every waypoint tens of map units across.
    const float screenSize =
      std::clamp((drawNode.mUnitCountScale * styleScale) / depthW, ui_MinWaypointSize, ui_MaxWaypointSize);
    const float size = screenSize * depthW;

    batcher.SetTexture(texture);

    const CD3DPrimBatcher::Vertex topLeft{avg.x - size, avg.y, avg.z + size, color, 0.0f, 1.0f};
    const CD3DPrimBatcher::Vertex topRight{avg.x - size, avg.y, avg.z - size, color, 0.0f, 0.0f};
    const CD3DPrimBatcher::Vertex bottomRight{avg.x + size, avg.y, avg.z - size, color, 1.0f, 0.0f};
    const CD3DPrimBatcher::Vertex bottomLeft{avg.x + size, avg.y, avg.z + size, color, 1.0f, 1.0f};
    batcher.DrawQuad(topLeft, topRight, bottomRight, bottomLeft);
  }

  /**
   * Added in our engine implementation (`ui_QueueReorder`): the per-node half of `ResolveCursorHighlightCommandId` -
   * frustum cull, projection and pick tolerance for one order node.
   */
  bool UICommandGraph::HitTestOrderNode(
    const GeomCamera3& camera,
    const UICommandGraphDrawNode& drawNode,
    const moho::math::Vector2f& cursorScreenPos,
    float& outScaledDistance
  )
  {
    const float invWeight = 1.0f / drawNode.mWeight;
    const moho::math::Vector3f avg{
      drawNode.mPositionSum.x * invWeight, drawNode.mPositionSum.y * invWeight, drawNode.mPositionSum.z * invWeight
    };

    // Frustum-cull the averaged anchor against the camera's view solid
    // before spending a projection + hit test on it.
    //
    // `CGeomSolid3` carries *outward*-facing plane normals, so a point is
    // outside the solid when its signed distance is positive - the same
    // convention `SolidContainsAabb` (moho/mesh/Mesh.cpp) rejects on
    //
    // Testing `<= 0` here instead inverted the whole predicate: every
    // command node actually on screen was discarded, the walk always fell
    // through to `bestCommandId == -1`, and so `CUIWorldView::
    // UpdateSelection` never wrote a real `CmdId` into `MouseInfo::
    // mIsDragger`. With that sentinel permanently -1, `DefaultModeFromDrag`
    // only ever answered COMMOD_Move, the "grab this command node" arm that
    // builds a `UICommandDragger` never ran, and no issued order could be
    // picked up and dragged anywhere.
    bool culledByFrustum = false;
    for (const moho::math::Plane3f& plane : camera.solid2.planes_) {
      const float signedDistance =
        ((plane.Normal.x * avg.x) + (plane.Normal.y * avg.y) + (plane.Normal.z * avg.z)) - plane.Constant;
      if (signedDistance > 0.0f) {
        culledByFrustum = true;
        break;
      }
    }
    if (culledByFrustum) {
      return false;
    }

    const moho::math::Vector2f screenPos = camera.Project(avg);
    const float dx = screenPos.x - cursorScreenPos.x;
    const float dy = screenPos.y - cursorScreenPos.y;
    const float pixelDistance = std::sqrt((dx * dx) + (dy * dy));

    const float depthW = camera.viewport.ProjectViewportWidthRow2(avg);
    float worldTolerance = drawNode.mUnitCountScale / depthW;
    worldTolerance = std::clamp(worldTolerance, ui_MinWaypointSize, ui_MaxWaypointSize);

    const float scaledTolerance = worldTolerance * depthW;
    float scaledDistance = depthW * pixelDistance;

    auto* const helper = drawNode.mHelperLink.GetObjectPtr();
    if (helper != nullptr && ResolveCommandIssueHelperCommandType(*helper) == EUnitCommandType::UNITCOMMAND_Ferry) {
      // Ferry waypoints get a small extra tolerance bonus so a ferry order's
      // markers are easier to pick back up under the cursor.
      scaledDistance -= 0.1f;
    }

    // `ui_CommandClickScale` is not a real symbol - see the
    // `ui_WaypointLineScale` doc comment in `UICommandGraph::LoadPathParams`
    // above: both the `ui_WaypointLineScale` and `ui_CommandClickScale` Lua
    // keys write the same global, and that is the one read here.
    if ((ui_WaypointLineScale * scaledTolerance) < scaledDistance) {
      return false;
    }

    outScaledDistance = scaledDistance;
    return true;
  }

  /**
   * see the declaration.
   */
  CmdId UICommandGraph::ResolveCursorHighlightCommandId(
    const GeomCamera3& camera,
    const moho::math::Vector2f& cursorScreenPos
  ) const
  {
    if (mMapAB0.empty() && !UserUnit::HasAnyTransportPreOrders()) {
      return -1;
    }

    float bestScaledDistance = scfa::pInf;
    CmdId bestCommandId = -1;

    for (auto& entry : mMapAB0) {
      const UICommandGraphDrawNode& drawNode = entry.second;

      float scaledDistance = 0.0f;
      if (!HitTestOrderNode(camera, drawNode, cursorScreenPos, scaledDistance)) {
        continue;
      }

      auto* const helper = drawNode.mHelperLink.GetObjectPtr();

      bool preemptsByLiveSelection = false;
      if (helper != nullptr) {
        preemptsByLiveSelection =
          SharesALiveEntity(mSession->GetSelection(), *ResolveCommandIssueCursorEntities(*helper));
      }

      if (bestScaledDistance > scaledDistance || preemptsByLiveSelection) {
        bestScaledDistance = scaledDistance;
        bestCommandId = drawNode.mCommandId;
      }
    }

    if (UserUnit::HasAnyTransportPreOrders() && mSession != nullptr) {
      std::unordered_set<std::int32_t> testedCommandIds;
      const bool shiftDown = MAUI_KeyIsDown(MKEY_SHIFT);
      for (const auto& entry : UserUnit::GetAllTransportPreOrders()) {
        const auto& orders = entry.second;
        if (orders.empty()) {
          continue;
        }
        UserEntity* const entity = mSession->LookupEntityId(static_cast<EntId>(entry.first));
        if (entity == nullptr) {
          continue;
        }
        const bool isSelected = (mSession->mSelection.Find(entity) != mSession->mSelection.end());
        if (!isSelected && !shiftDown) {
          continue;
        }

        for (const SSTICommandIssueData& order : orders) {
          if (order.nextCommandId > 0 && !testedCommandIds.insert(order.nextCommandId).second) {
            continue;
          }
          moho::math::Vector3f targetPos = order.mTarget.mPos;
          if (order.mTarget.mType == EAiTargetType::AITARGET_Entity) {
            if (UserEntity* const targetEnt = mSession->LookupEntityId(static_cast<EntId>(order.mTarget.mEntityId))) {
              const UserUnit* const targetUnit = targetEnt->IsUserUnit();
              if (targetUnit != nullptr && targetUnit->HasSelectionBracketPositionOverride()) {
                targetPos = targetUnit->GetSelectionBracketPositionOverride();
              } else {
                targetPos = targetEnt->mVariableData.mCurTransform.pos_;
              }
            }
          }

          bool culledByFrustum = false;
          for (const moho::math::Plane3f& plane : camera.solid2.planes_) {
            const float signedDistance =
              ((plane.Normal.x * targetPos.x) + (plane.Normal.y * targetPos.y) + (plane.Normal.z * targetPos.z)) -
              plane.Constant;
            if (signedDistance > 0.0f) {
              culledByFrustum = true;
              break;
            }
          }
          if (culledByFrustum) {
            continue;
          }

          const moho::math::Vector2f screenPos = camera.Project(targetPos);
          const float dx = screenPos.x - cursorScreenPos.x;
          const float dy = screenPos.y - cursorScreenPos.y;
          const float pixelDistance = std::sqrt((dx * dx) + (dy * dy));

          const float depthW = camera.viewport.ProjectViewportWidthRow2(targetPos);
          float worldTolerance = 1.0f / depthW;
          worldTolerance = std::clamp(worldTolerance, ui_MinWaypointSize, ui_MaxWaypointSize);

          const float scaledTolerance = worldTolerance * depthW;
          const float scaledDistance = depthW * pixelDistance;

          if ((ui_WaypointLineScale * scaledTolerance) < scaledDistance) {
            continue;
          }

          if (bestScaledDistance > scaledDistance) {
            bestScaledDistance = scaledDistance;
            bestCommandId = order.nextCommandId;
          }
        }
      }
    }

    return bestCommandId;
  }

  CmdId UICommandGraph::ResolveDropTargetCommandId(
    const GeomCamera3& camera,
    const moho::math::Vector2f& cursorScreenPos,
    const CmdId draggedCommandId
  ) const
  {
    float bestScaledDistance = scfa::pInf;
    CmdId bestCommandId = -1;
    for (const auto& entry : mMapAB0) {
      const UICommandGraphDrawNode& drawNode = entry.second;
      if (drawNode.mCommandId == draggedCommandId || !drawNode.mHelperLink.HasValue()) {
        continue;
      }
      float scaledDistance = 0.0f;
      if (HitTestOrderNode(camera, drawNode, cursorScreenPos, scaledDistance) && scaledDistance < bestScaledDistance) {
        bestScaledDistance = scaledDistance;
        bestCommandId = drawNode.mCommandId;
      }
    }
    return bestCommandId;
  }

  /**
   * Poses the node's owned mesh instance at its resolved position (the averaged `mPositionSum/mWeight` anchor when
   * `mHasResolvedPosition`, otherwise the anchor `ResolveCommandGraphAnchorWorldPosition` resolves from the owning.
   */
  void UICommandGraph::DrawPositionNodeMesh(
    UICommandGraphDrawNode& drawNode,
    CD3DPrimBatcher& batcher
  ) const
  {
    if (!drawNode.mMeshInstance) {
      return;
    }
    auto* const helper = drawNode.mHelperLink.GetObjectPtr();
    if (helper == nullptr) {
      return;
    }

    moho::math::Vector3f anchor{};
    const RUnitBlueprint* unitBlueprint = nullptr;

    if (drawNode.mHasResolvedPosition) {
      const REntityBlueprint* const blueprint = helper->mConstantData.blueprint;
      if (blueprint == nullptr || !blueprint->IsUnitBlueprint()) {
        return;
      }
      unitBlueprint = static_cast<const RUnitBlueprint*>(blueprint);

      const float invWeight = 1.0f / drawNode.mWeight;
      anchor = {
        drawNode.mPositionSum.x * invWeight, drawNode.mPositionSum.y * invWeight, drawNode.mPositionSum.z * invWeight
      };
    } else {
      anchor = ResolveCommandGraphAnchorWorldPosition(*helper);
    }

    const VTransform transform{anchor, moho::math::Quaternionf{1.0f, 0.0f, 0.0f, 0.0f}};
    drawNode.mMeshInstance->SetStance(transform, transform);

    if (unitBlueprint == nullptr) {
      return;
    }

    CHeightField* const heightField = mSession->mWldMap->mTerrainRes->GetHeightField();
    CameraImpl* const camera = CAM_GetCamera(scfa::StrArg("WorldCamera"));
    // A placeable node draws 0xD800D800 (ARGB: 84% alpha, pure green) and a
    // rejected one 0xD8D80000 (same alpha, pure red). With 0xD8000000, which is
    // transparent black, the footprint outline under a dragged building gave no
    // indication of whether the drop would be accepted.
    const std::uint32_t color = drawNode.mIsVisible ? 0xD800D800u : 0xD8D80000u;
    DrawUnitSkirt(heightField, unitBlueprint, camera->CameraGetView(), anchor, mSession, &batcher, color);
  }

  /**
   * Draws the "ETA: mm:ss" text label above one command-graph draw node, gated by the "display_eta" option, the command
   * not yet being due (`drawNode.mCompletionTick - mSession->mGameTick < 0` skips), and.
   */
  void UICommandGraph::DisplayCommandNode(
    const GeomCamera3& camera,
    const UICommandGraphDrawNode& drawNode,
    CD3DPrimBatcher& batcher
  ) const
  {
    if (!drawNode.mHelperLink.HasValue()) {
      return;
    }

    const std::int32_t beatsUntilDue = static_cast<std::int32_t>(drawNode.mCompletionTick) - mSession->mGameTick;
    if (beatsUntilDue < 0) {
      return;
    }

    auto* const helper = drawNode.mHelperLink.GetObjectPtr();
    const auto commandType = ResolveCommandIssueHelperCommandType(*helper);
    const CommandGraphNode& node = mNodes[static_cast<std::size_t>(commandType)];

    const float invWeight = 1.0f / drawNode.mWeight;
    const moho::math::Vector3f avg{
      drawNode.mPositionSum.x * invWeight, drawNode.mPositionSum.y * invWeight, drawNode.mPositionSum.z * invWeight
    };

    float styleScale = 0.0f;
    switch (ResolveDrawNodeHighlightState(const_cast<UICommandGraphDrawNode&>(drawNode))) {
    case ECommandNodeHighlightState::Normal:
      if (camera.viewport.ProjectViewportDepthRow1(avg) >= ui_MaxTextLOD) {
        return;
      }
      styleScale = node.mWaypointScale;
      break;
    case ECommandNodeHighlightState::Highlighted:
      styleScale = node.mWaypointHighlightScale;
      break;
    case ECommandNodeHighlightState::Selected:
      styleScale = node.mWaypointSelectedScale;
      break;
    }

    const float glyphScale = drawNode.mUnitCountScale * styleScale;

    if (!OPTIONS_GetBool("display_eta")) {
      return;
    }

    const float seconds = static_cast<float>(beatsUntilDue) * 0.1f;
    const auto truncSeconds = static_cast<std::int32_t>(std::trunc(seconds));
    const fa::string label = scfa::STR_Printf("ETA: %d.%02d", truncSeconds / 60, truncSeconds % 60);

    const moho::math::Vector3f textAnchor{avg.x + glyphScale, avg.y, avg.z - glyphScale};
    const moho::math::Vector2f projected = camera.Project(textAnchor);
    const moho::math::Vector2f screenPos{
      static_cast<float>(static_cast<std::int32_t>(projected.x + 1.0f)),
      static_cast<float>(static_cast<std::int32_t>(projected.y - (mDebugFont.tex->mDescent + 1.0f)))
    };

    // Color/scale use this file's other text-draw defaults (opaque white,
    // unscaled) pending a dedicated re-verification.
    mDebugFont.tex->Render2D(
      scfa::StrArg(label.c_str()), &batcher, screenPos, 0xFFFFFFFFu, 1.0f, platform::kPositiveNaN
    );
  }

  /**
   * Draws one command-graph "orderline" ribbon segment between two draw nodes' averaged positions via
   * `EmitHermiteRibbonSegments`.
   */
  void UICommandGraph::DrawCommandOrderline(
    const GeomCamera3& camera,
    CD3DPrimBatcher& batcher,
    const std::int32_t tick,
    const float tickFraction,
    const CommandGraphEdge& edge,
    const bool isGlow
  ) const
  {
    UICommandGraphDrawNode* const fromNode = edge.mFromNode;
    if (fromNode == nullptr) {
      return;
    }
    UICommandGraphDrawNode* const toNode = edge.mToNode;
    if (toNode == nullptr) {
      return;
    }
    auto* const ownerHelper = toNode->mHelperLink.GetObjectPtr();
    if (ownerHelper == nullptr) {
      return;
    }

    const float fromInvWeight = 1.0f / fromNode->mWeight;
    const moho::math::Vector3f fromPos{
      fromNode->mPositionSum.x * fromInvWeight,
      fromNode->mPositionSum.y * fromInvWeight,
      fromNode->mPositionSum.z * fromInvWeight
    };
    const float toInvWeight = 1.0f / toNode->mWeight;
    const moho::math::Vector3f toPos{
      toNode->mPositionSum.x * toInvWeight, toNode->mPositionSum.y * toInvWeight, toNode->mPositionSum.z * toInvWeight
    };

    const float widthFromDepth = camera.viewport.ProjectViewportWidthRow2(fromPos) * 2.0f;
    const float widthToDepth = camera.viewport.ProjectViewportWidthRow2(toPos) * 2.0f;
    const float width = (edge.mBaseWidth + std::max(widthFromDepth, widthToDepth)) * ui_WaypointLineScale;

    moho::math::Vector3f direction{toPos.x - fromPos.x, toPos.y - fromPos.y, toPos.z - fromPos.z};
    direction.Normalize();

    moho::math::Vector3f fromTangent = direction;
    if (
      fromNode->mOrientationHint.x != 0.0f || fromNode->mOrientationHint.y != 0.0f ||
      fromNode->mOrientationHint.z != 0.0f
    ) {
      fromTangent = fromNode->mOrientationHint;
    }
    moho::math::Vector3f toTangent = direction;
    if (
      toNode->mOrientationHint.x != 0.0f || toNode->mOrientationHint.y != 0.0f || toNode->mOrientationHint.z != 0.0f
    ) {
      toTangent = toNode->mOrientationHint;
    }

    const float segmentLength = std::sqrt(
      ((toPos.x - fromPos.x) * (toPos.x - fromPos.x) + (toPos.y - fromPos.y) * (toPos.y - fromPos.y)) +
      (toPos.z - fromPos.z) * (toPos.z - fromPos.z)
    );
    const float smoothRadius = std::min(segmentLength * 0.25f, ui_CurveSmoothness * width);

    const auto commandType = ResolveCommandIssueHelperCommandType(*ownerHelper);
    const CommandGraphNode& node = mNodes[static_cast<std::size_t>(commandType)];

    std::uint32_t color;
    float glow;
    if (edge.mForceHighlightStyle) {
      color = node.mOrderlineHighlightColor;
      glow = node.mOrderlineHighlightGlow;
    } else {
      switch (ResolveDrawNodeHighlightState(*toNode)) {
      case ECommandNodeHighlightState::Selected:
        color = node.mOrderlineSelectedColor;
        glow = node.mOrderlineSelectedGlow;
        break;
      case ECommandNodeHighlightState::Highlighted:
        color = node.mOrderlineHighlightColor;
        glow = node.mOrderlineHighlightGlow;
        break;
      case ECommandNodeHighlightState::Normal:
      default:
        color = node.mOrderlineColor;
        glow = node.mOrderlineGlow;
        break;
      }
    }
    if (isGlow) {
      color &= static_cast<std::uint32_t>(static_cast<std::uint8_t>(glow * 255.0f)) << 24;
    } else if (OrderLinesStrengthened()) {
      // the same line laid twice: 20 % (units not under the cursor) becomes 36 %, full stays full
      const std::uint32_t clear = 255u - (color >> 24);
      color = (color & 0x00FFFFFFu) | ((255u - clear * clear / 255u) << 24);
    }

    const float uStart = 1.0f - fa::fmod((static_cast<double>(tick) + tickFraction) * node.mOrderlineAnimRate, 1.0);

    EmitHermiteRibbonSegments(
      batcher,
      fromPos,
      toPos,
      moho::math::Vector3f{fromTangent.x * smoothRadius, fromTangent.y * smoothRadius, fromTangent.z * smoothRadius},
      moho::math::Vector3f{toTangent.x * smoothRadius, toTangent.y * smoothRadius, toTangent.z * smoothRadius},
      width,
      color,
      uStart,
      node.mOrderlineAspectRatio
    );
  }
  namespace
  {

    /**
     * Forward declarations: reopens the same file-scope anonymous namespace that defines these two sentinel-headed
     * RB-tree walkers further below (by the selection/save-tree helpers), so `DrawCommandGraphMesh` below.
     */
    template <typename TNode>
    [[nodiscard]] bool IsSentinelNode(const TNode* node);
    template <typename TNode>
    [[nodiscard]] TNode* NextTreeNode(TNode* node);
    template <typename TNode>
    [[nodiscard]] TNode* PrevTreeNode(TNode* node);
  } // namespace

  /**
   * The per-frame command-graph render pass.
   */
  void UICommandGraph::DrawCommandGraphMesh(
    const GeomCamera3& camera,
    CD3DPrimBatcher& batcher,
    const std::int32_t tick,
    const float tickFraction
  )
  {
    batcher.Flush();

    // Pass A: opaque orderlines, bucketed by texture; twice when strengthened, for the texture's own see-through body.
    for (int lay = OrderLinesStrengthened() ? 2 : 1; lay > 0; --lay) {
      (void)batcher.Setup("TCommand");
      batcher.SetViewProjMatrix(camera);
      for (CommandGraphTreeNode* node = mCommandGraphTree.mHead->mLeft;
           node != nullptr && node != mCommandGraphTree.mHead;
           node = NextTreeNode(node)) {
        CommandGraphTreeBucket& bucket = node->mBucket;
        batcher.SetTexture(bucket.mTexture);
        for (CommandGraphEdge* const edge : bucket.mEdges) {
          DrawCommandOrderline(camera, batcher, tick, tickFraction, *edge, /*isGlow=*/false);
        }
      }
      DrawPreOrderLines(camera, batcher, tick, tickFraction, /*isGlow=*/false);
      batcher.Flush();
    }

    // Pass B: glow overlay for the same orderlines.
    (void)batcher.Setup("TCommandGlow");
    batcher.SetViewProjMatrix(camera);
    for (CommandGraphTreeNode* node = mCommandGraphTree.mHead->mLeft;
         node != nullptr && node != mCommandGraphTree.mHead;
         node = NextTreeNode(node)) {
      CommandGraphTreeBucket& bucket = node->mBucket;
      batcher.SetTexture(bucket.mTexture);
      for (CommandGraphEdge* const edge : bucket.mEdges) {
        DrawCommandOrderline(camera, batcher, tick, tickFraction, *edge, /*isGlow=*/true);
      }
    }
    DrawPreOrderLines(camera, batcher, tick, tickFraction, /*isGlow=*/true);
    batcher.Flush();

    // Pass C: waypoint marker billboards.
    (void)batcher.Setup("TAlphaBlendLinearSampleNoDepth");
    for (auto& entry : mMapAB0) {
      DrawWaypointMarker(camera, batcher, entry.second);
    }
    DrawPreOrderWaypointMarkers(camera, batcher);
    batcher.Flush();

    // Pass D: position-node meshes/skirts, over a flat white texture.
    (void)batcher.Setup("TAlphaBlendLinearSample");
    batcher.SetTexture(CD3DBatchTexture::FromSolidColor(0xFFFFFFFFu));
    for (auto& entry : mMapAB0) {
      DrawPositionNodeMesh(entry.second, batcher);
    }
    DrawPreOrderSkirts(camera, batcher);
    batcher.Flush();

    // Pass E: optional path-preview overlay, then switch to a screen-space
    // pixel projection for the ETA text pass below.
    (void)batcher.Setup("TCommandOther");
    if (ui_DrawPathPreview) {
      DrawPathPreview(*this, camera, batcher, tick, tickFraction);
    }

    batcher.SetProjectionMatrix(MakeViewportPixelProjection(camera));
    batcher.SetViewMatrix(VMatrix4::Identity());

    // Pass F: per-node ETA text labels, in the screen-space projection just set.
    for (auto& entry : mMapAB0) {
      DisplayCommandNode(camera, entry.second, batcher);
    }
    batcher.Flush();
  }

  /**
   * Not a distinct binary function - `UICommandGraph` is only a complete type in this file, so
   * `UICommandGraph::ResolveCursorHighlightCommandId` needs a wrapper here.
   */
  CmdId ResolveCommandGraphCursorHighlightIfPresent(
    UICommandGraph* const graph,
    const GeomCamera3& camera,
    const moho::math::Vector2f& cursorScreenPos
  )
  {
    if (graph == nullptr) {
      return -1;
    }
    return graph->ResolveCursorHighlightCommandId(camera, cursorScreenPos);
  }

  /**
   * Forward declarations for functions `DrawPathPreview` below needs whose own out-of-line definitions live later in
   * this TU (`func_ GetRightMouseButtonAction`, at global scope, is referenced by the linker at global scope so its.
   */
  moho::math::Vector3f*
  MultQuadVec(moho::math::Vector3f* dest, const moho::math::Vector3f* vec, const moho::math::Quaternionf* quat);

  /**
   * Draws the active move-command's path-preview ribbon: either the Ramer-Douglas-Peucker-simplified world-space path
   * sampled from the previewed army's runtime cell-position scratch buffer (`ui_PathPreview` on).
   */
  void DrawPathPreview(
    UICommandGraph& graph,
    const GeomCamera3& camera,
    CD3DPrimBatcher& batcher,
    const std::int32_t tick,
    const float tickFraction
  )
  {
    CWldSession* const session = graph.mSession;

    const std::int32_t focusArmy = session->FocusArmy;
    if (focusArmy < 0) {
      return;
    }
    UserArmy* const army = session->userArmies[focusArmy];
    if (army == nullptr) {
      return;
    }

    const SArmyPathPreview& preview = army->mVarDat.mPathPreview;
    const std::size_t cellCount = preview.mCells.size();
    // The meta dword is only ever a real descriptor pointer once the army's
    // scratch buffer has been populated for STI/path-preview display; a
    // fresh/never-populated army leaves it null.
    const SFootprint* const footprint = preview.mFootprint;

    fa::list<moho::math::Vector3f> simplifiedPath{};
    float capWidthSeed = 0.0f;

    if (ui_PathPreview) {
      if (footprint == nullptr || cellCount < 2) {
        return;
      }

      capWidthSeed = static_cast<float>(footprint->mSizeX);

      STIMap* const stiMap = session->GetSTIMap();
      const SOCellPos* const cellPositions = preview.mCells.data();

      // Every slot is overwritten by the loop immediately below, so the broadcast
      // fill value never survives to be observed.
      fa::vector<moho::math::Vector3f> worldPts(cellCount);
      for (std::size_t i = 0; i < cellCount; ++i) {
        worldPts[i] = COORDS_ToWorldPos(
          stiMap, cellPositions[i], static_cast<ELayer>(footprint->mOccupancyCaps), footprint->mSizeX, footprint->mSizeZ
        );
      }

      simplifiedPath.push_back(worldPts.front());
      simplifiedPath.push_back(worldPts.back());
      SimplifyPathSpan(
        worldPts, 0, static_cast<std::int32_t>(cellCount) - 1, simplifiedPath, --simplifiedPath.end(), ui_PathSmoothness
      );
    } else {
      if (!session->CursorInfo().mHitValid) {
        return;
      }

      UserUnit* const subject = PickPathPreviewSubject(const_cast<WeakSet<UserEntity>&>(session->GetSelection()));
      if (subject == nullptr) {
        return;
      }

      IUnit* const subjectBridge = GetIUnitBridge(subject);
      // `GetBlueprint()` (IUnit slot 7) -- the first byte of the blueprint's
      // inline `REntityBlueprint::mFootprint`, i.e. the same footprint
      // `mSizeX` the ui_PathPreview branch above reads from its descriptor. It
      // was a raw `[216]` byte index into the blueprint.
      capWidthSeed = static_cast<float>(subjectBridge->GetBlueprint()->mFootprint.mSizeX);

      moho::math::Vector3f endPos = subjectBridge->GetPosition();
      if (MAUI_KeyIsDown(MKEY_SHIFT)) {
        // The unit's most recently queued command-issue helper.
        const UserCommandIssueHelper* const anchorHelper = GetLastQueuedUserCommandAnchor(subject);
        if (anchorHelper != nullptr) {
          endPos = ResolveCommandGraphAnchorWorldPosition(const_cast<UserCommandIssueHelper&>(*anchorHelper));
        }
      }

      simplifiedPath.push_back(session->CursorInfo().mMouseWorldPos);
      simplifiedPath.push_back(endPos);
    }

    // Two distinct distance-based scale terms, both read off the camera's
    // world/view-matrix row via the front preview point - confirmed distinct
    // (not the same term reused) by their different scale constants and by
    // `capDivisor` alone folding in `capWidthSeed` as a floor: capDivisor -
    // denominator for the arrowhead cap offset below. maxWidthTerm - the ribbon
    // half-width term.
    const float frontProjected = camera.viewport.ProjectViewportWidthRow2(simplifiedPath.front());
    const float capDivisor = std::max(capWidthSeed, frontProjected * 3.0f) * 0.2f;

    float maxWidthTerm = frontProjected * 2.0f;
    const float backProjected = camera.viewport.ProjectViewportWidthRow2(simplifiedPath.back()) * 2.0f;
    if (backProjected > maxWidthTerm) {
      maxWidthTerm = backProjected;
    }

    const LuaPlus::LuaObject waypointModule = SCR_Import(g_UIManager->mLuaState, "/lua/ui/game/commandwaypoint.lua");
    LuaPlus::LuaFunction<float> calculateWaypointLineWidth{waypointModule["CalculateWaypointLineWidth"]};
    const float luaWidth = calculateWaypointLineWidth(static_cast<unsigned int>(session->GetSelection().Size()));

    const float finalWidth = (maxWidthTerm + luaWidth) * ui_WaypointLineScale;

    // Mode 7 is `COMMOD_CancelCommandMode`, the value
    // `func_GetRightMouseButtonAction` writes when a UI command mode is already
    // engaged - this comparison is how that value was first sighted, and it was
    // dead until the writer was restored.
    CommandModeData commandData{};
    (void)func_GetRightMouseButtonAction(&commandData, &session->CursorInfo(), 0, session);
    if (commandData.mMode == COMMOD_CancelCommandMode) {
      CommandModeData scratch{};
      (void)session->GetLeftMouseButtonAction(&scratch, &session->CursorInfo(), 0);
    }

    const ERuleBPUnitCommandCaps caps = (commandData.mMode == COMMOD_Order) ? commandData.mCommandCaps : RULEUCC_Move;
    UICommandGraph::CommandGraphNode& node = graph.mNodes[static_cast<std::size_t>(UnitCommandCapToCommandType(caps))];

    if (node.mOrderlineTexture.get() != nullptr) {
      // The orderline sheet goes by value to the sheet overload of SetTexture.
      batcher.SetTexture(node.mOrderlineTexture);
    } else {
      batcher.SetTexture(CD3DBatchTexture::FromSolidColor(0xFFFFFFFFu));
    }

    const bool hasArrowhead = node.mArrowheadTexture.get() != nullptr;
    const float uStart = 1.0f - fa::fmod((static_cast<double>(tick) + tickFraction) * node.mOrderlineAnimRate, 1.0);

    for (auto it = simplifiedPath.begin(); it != simplifiedPath.end(); ++it) {
      auto next = it;
      ++next;
      if (next == simplifiedPath.end()) {
        break;
      }

      moho::math::Vector3f p0 = *it;
      moho::math::Vector3f p1 = *next;
      const bool isLastSegment = [&] {
        auto afterNext = next;
        ++afterNext;
        return afterNext == simplifiedPath.end();
      }();

      if (isLastSegment && hasArrowhead) {
        moho::math::Vector3f direction{p1.x - p0.x, p1.y - p0.y, p1.z - p0.z};
        direction.Normalize();
        p1 = moho::math::Vector3f{
          p1.x + direction.x * finalWidth, p1.y + direction.y * finalWidth, p1.z + direction.z * finalWidth
        };
      }

      auto prevOfIt = it;
      const bool hasPrevOfIt = (it != simplifiedPath.begin());
      if (hasPrevOfIt) {
        --prevOfIt;
      }
      auto afterNext = next;
      ++afterNext;
      const bool hasAfterNext = (afterNext != simplifiedPath.end());

      moho::math::Vector3f t0{p1.x - p0.x, p1.y - p0.y, p1.z - p0.z};
      if (hasPrevOfIt) {
        t0 = moho::math::Vector3f{p1.x - prevOfIt->x, p1.y - prevOfIt->y, p1.z - prevOfIt->z};
      }
      const float t0Len = std::sqrt(t0.x * t0.x + t0.y * t0.y + t0.z * t0.z);
      if (t0Len > ui_PathSmoothness && t0Len > 0.0f) {
        const float scale = ui_PathSmoothness / t0Len;
        t0 = moho::math::Vector3f{t0.x * scale, t0.y * scale, t0.z * scale};
      }

      moho::math::Vector3f t1{p1.x - p0.x, p1.y - p0.y, p1.z - p0.z};
      if (hasAfterNext) {
        t1 = moho::math::Vector3f{afterNext->x - p0.x, afterNext->y - p0.y, afterNext->z - p0.z};
      }
      const float t1Len = std::sqrt(t1.x * t1.x + t1.y * t1.y + t1.z * t1.z);
      if (t1Len > ui_PathSmoothness && t1Len > 0.0f) {
        const float scale = ui_PathSmoothness / t1Len;
        t1 = moho::math::Vector3f{t1.x * scale, t1.y * scale, t1.z * scale};
      }

      EmitHermiteRibbonSegments(
        batcher, p0, p1, t0, t1, finalWidth, node.mOrderlineSelectedColor, uStart, node.mOrderlineAspectRatio
      );

      if (isLastSegment && hasArrowhead) {
        const float capOffset = (finalWidth / capDivisor) * node.mArrowheadCapOffset;
        batcher.Flush();
        batcher.SetTexture(node.mArrowheadTexture);

        moho::math::Vector3f direction{p1.x - p0.x, p1.y - p0.y, p1.z - p0.z};
        direction.Normalize();
        const moho::math::Vector3f capCenter{
          p1.x + direction.x * capOffset, p1.y + direction.y * capOffset, p1.z + direction.z * capOffset
        };
        const moho::math::Quaternionf orient = COORDS_Orient(direction);

        moho::math::Vector3f corners[4] = {
          {-finalWidth, 0.0f, -finalWidth},
          {-finalWidth, 0.0f, finalWidth},
          {finalWidth, 0.0f, finalWidth},
          {finalWidth, 0.0f, -finalWidth}
        };
        for (moho::math::Vector3f& corner : corners) {
          moho::math::Vector3f rotated{};
          (void)MultQuadVec(&rotated, &corner, &orient);
          corner = moho::math::Vector3f{capCenter.x + rotated.x, capCenter.y + rotated.y, capCenter.z + rotated.z};
        }

        batcher.DrawQuad(
          CD3DPrimBatcher::Vertex{corners[0].x, corners[0].y, corners[0].z, 0xFFFFFFFFu, 0.0f, 1.0f},
          CD3DPrimBatcher::Vertex{corners[1].x, corners[1].y, corners[1].z, 0xFFFFFFFFu, 0.0f, 0.0f},
          CD3DPrimBatcher::Vertex{corners[2].x, corners[2].y, corners[2].z, 0xFFFFFFFFu, 1.0f, 0.0f},
          CD3DPrimBatcher::Vertex{corners[3].x, corners[3].y, corners[3].z, 0xFFFFFFFFu, 1.0f, 1.0f}
        );
      }
    }
  }

  UICommandGraph::UICommandGraph(
    CWldSession* const session
  )
    : mNeedsRebuild(1u)
    , mPreOrdersOnly(0u)
    , mNodes{}
    , mSession(session)
    , mSessionRes1(session ? session->mCommandManager : nullptr)
    , mDebugFont()
    , mMapAB0{}
    , mMapAB1{}
    , mMapC{}
    , mMapD{}
    , mCommandGraphTree{}
  {
    InitTree(mCommandGraphTree);

    try {
      mDebugFont = CD3DFont::Create(10, "Andale Mono");

      LoadPathParams();
      LoadWaypointParams();
      CreateMeshes();
      OnCommandGraphShow(mSession ? mSession->mState : nullptr, true);
    } catch (...) {
      // Its existing manual representation needs the same cleanup here; the
      // typed maps and counted font then unwind as ordinary members.
      DestroyTree(mCommandGraphTree);
      throw;
    }
  }

  UICommandGraph::UICommandGraph(
    CWldSession* const session,
    PreOrdersOnlyTag
  )
    : mNeedsRebuild(0u)
    , mPreOrdersOnly(1u)
    , mNodes{}
    , mSession(session)
    , mSessionRes1(session ? session->mCommandManager : nullptr)
    , mDebugFont()
    , mMapAB0{}
    , mMapAB1{}
    , mMapC{}
    , mMapD{}
    , mCommandGraphTree{}
  {
    InitTree(mCommandGraphTree);
    try {
      LoadWaypointParams();
    } catch (...) {
      DestroyTree(mCommandGraphTree);
      throw;
    }
  }

  UICommandGraph::~UICommandGraph()
  {
    ClearPreOrderGhostMeshes();
    if (mPreOrdersOnly == 0u) {
      OnCommandGraphShow(mSession ? mSession->mState : nullptr, false);
    }
    DestroyTree(mCommandGraphTree);
  }
  namespace
  {
    // The orphan and visibility sets are `CWldSession::mOrphans` and
    // `CWldSession::mVizUpdates`, two bare 12-byte `WeakSet<UserEntity>`
    // headers; they were reached through two padded overlays here that laid a
    // 16-byte `WeakSet<UserEntity>` over each. The cursor snapshot at
    // Is `CWldSession::CursorInfo()`, not a third padded overlay.

    template <typename TNode>
    [[nodiscard]] bool IsSentinelNode(
      const TNode* const node
    )
    {
      return !node || node->mIsSentinel != 0u;
    }

    template <typename TNode>
    [[nodiscard]] TNode* NextTreeNode(
      TNode* node
    )
    {
      if (!node || IsSentinelNode(node)) {
        return node;
      }

      if (!IsSentinelNode(node->mRight)) {
        node = node->mRight;
        while (!IsSentinelNode(node->mLeft)) {
          node = node->mLeft;
        }
        return node;
      }

      TNode* parent = node->mParent;
      while (!IsSentinelNode(parent) && node == parent->mRight) {
        node = parent;
        parent = parent->mParent;
      }
      return parent;
    }

    /**
     * Predecessor mirror of `NextTreeNode` above.
     */
    template <typename TNode>
    [[nodiscard]] TNode* PrevTreeNode(
      TNode* node
    )
    {
      if (!node || IsSentinelNode(node)) {
        return node;
      }

      if (!IsSentinelNode(node->mLeft)) {
        node = node->mLeft;
        while (!IsSentinelNode(node->mRight)) {
          node = node->mRight;
        }
        return node;
      }

      TNode* parent = node->mParent;
      while (!IsSentinelNode(parent) && node == parent->mLeft) {
        node = parent;
        parent = parent->mParent;
      }
      return parent;
    }
  } // namespace

  /**
   * Ten sim ticks a second - the rate both order-graph estimators below convert
   * their real-time answer into the tick numbers `ResolveDrawNodeCompletionTick`
   * propagates.
   */
  constexpr float kCommandGraphTicksPerSecond = 10.0f;

  /**
   * see the declaration above `RebuildCommandQueueNodes`. The edge takes its command from the order it leads *to*. It
   * is spelled with this file's `WeakSet<UserEntity>::Iterator_inc` shape.
   */
  std::int32_t EstimateEdgeTravelTicks(
    const UICommandGraph::CommandGraphEdge& edge
  )
  {
    // Both endpoints accumulate a position *sum* plus a weight so several units
    // sharing one queue average into a single anchor; each side divides by its
    // own weight before the separation is taken.
    const moho::math::Vector3f fromCentroid = DrawNodeCentroid(*edge.mFromNode);
    const moho::math::Vector3f toCentroid = DrawNodeCentroid(*edge.mToNode);

    const float deltaX = fromCentroid.x - toCentroid.x;
    const float deltaY = fromCentroid.y - toCentroid.y;
    const float deltaZ = fromCentroid.z - toCentroid.z;
    const float distance = std::sqrt(((deltaX * deltaX) + (deltaY * deltaY)) + (deltaZ * deltaZ));

    auto* const helper = edge.mToNode->mHelperLink.GetObjectPtr();

    switch (ResolveCommandIssueHelperCommandType(*helper)) {
    case EUnitCommandType::UNITCOMMAND_Move:
    case EUnitCommandType::UNITCOMMAND_FormMove:
    case EUnitCommandType::UNITCOMMAND_BuildMobile:
    case EUnitCommandType::UNITCOMMAND_Attack:
    case EUnitCommandType::UNITCOMMAND_FormAttack:
    case EUnitCommandType::UNITCOMMAND_Patrol:
    case EUnitCommandType::UNITCOMMAND_FormPatrol:
    case EUnitCommandType::UNITCOMMAND_AggressiveMove:
    case EUnitCommandType::UNITCOMMAND_FormAggressiveMove:
      break;

    default:
      // Nothing else walks a unit across the map, so it costs no travel time.
      return 0;
    }

    // The walk runs over a copy of the helper's units rather than the live
    // cache: the copy constructor drops the source's dead entries as it reads.
    const WeakSet<UserUnit> liveTargets(*ResolveCommandIssueCursorEntities(*helper));

    float slowestSpeed = std::numeric_limits<float>::max();
    for (UserUnit* const unit : liveTargets) {
      // Air units are held to their airspeed and everything else to its ground
      // speed. A unit with no positive speed of either kind is skipped rather
      // than making the whole orderline infinitely slow.
      const RUnitBlueprint* const blueprint = GetIUnitBridge(unit)->GetBlueprint();
      const float unitSpeed = (blueprint->Air.CanFly != 0u) ? blueprint->Air.MaxAirspeed : blueprint->Physics.MaxSpeed;
      if (unitSpeed > 0.0f && slowestSpeed > unitSpeed) {
        slowestSpeed = unitSpeed;
      }
    }

    // A set with nothing movable in it leaves the seed untouched, and both ends
    // of the range are re-tested before dividing by it.
    if (slowestSpeed >= std::numeric_limits<float>::max() || slowestSpeed <= 0.0f) {
      return 0;
    }

    return static_cast<std::int32_t>(std::ceil((distance * kCommandGraphTicksPerSecond) / slowestSpeed));
  }
  namespace
  {

    /**
     * Resolves the entity `unit` is currently focused on (building, repairing, assisting): reads the replicated focus
     * id -- `mUnitVarDat` `.mFocusUnit`.
     */
    [[nodiscard]] UserEntity* ResolveUnitFocusEntity(
      const UserUnit* const unit
    )
    {
      CWldSession* const session = moho::WLD_GetSession();
      if (unit == nullptr || session == nullptr) {
        return nullptr;
      }

      return session->LookupEntityId(unit->mUnitVarDat.mFocusUnit);
    }
  } // namespace

  /**
   * see the declaration above `RebuildCommandQueueNodes`. It sits here rather than beside `EstimateEdgeTravelTicks`
   * because it needs `ResolveUnitFocusEntity` from the anonymous namespace above.
   */
  std::int32_t EstimateDrawNodeWorkTicks(
    UICommandGraph& graph,
    UICommandGraph::UICommandGraphDrawNode& drawNode
  )
  {
    LuaPlus::LuaState* const state = GetUiManagerGlobalLaneA()->mLuaState;

    auto* const helper = drawNode.mHelperLink.GetObjectPtr();
    if (helper == nullptr) {
      return 0;
    }

    // The resolver is not pure - it unlinks the transient anchor sample from
    // whatever weak-entity chain the lookup joined it to.
    if (ResolveCommandTargetEntity(*helper) != nullptr) {
      (void)ResolveCommandTargetEntity(*helper)->IsUserUnit();
    }

    REntityBlueprint* const orderedBlueprint = helper->mConstantData.blueprint;

    // Seeds: a command nobody is working on yet still has all of its work left,
    // and no assisting unit means no build rate at all.
    float remainingWorkFraction = 1.0f;
    float combinedBuildRate = 0.0f;

    // Only the two build orders carry work; the order graph treats everything
    // else as costing no time.
    if (
      ResolveCommandIssueHelperCommandType(*helper) != EUnitCommandType::UNITCOMMAND_BuildMobile &&
      ResolveCommandIssueHelperCommandType(*helper) != EUnitCommandType::UNITCOMMAND_BuildFactory
    ) {
      return 0;
    }

    LuaPlus::LuaObject gameModule = SCR_Import(state, "/lua/game.lua");
    LuaPlus::LuaObject constructEconomyModelObject = gameModule["GetConstructEconomyModel"];
    LuaPlus::LuaFunction<> getConstructEconomyModel(constructEconomyModelObject);

    // Engineers and factories are the two things that can pour build power into
    // an order, so the walk below tests membership of their union once per unit.
    const EntityCategorySet* const factoryCategory = graph.mSession->mRules->GetEntityCategory("FACTORY");
    const EntityCategorySet* const engineerCategory = graph.mSession->mRules->GetEntityCategory("ENGINEER");
    EntityCategorySet assistingCategory{};
    (void)func_EntityCategoryAdd(engineerCategory, &assistingCategory, factoryCategory);

    for (UserUnit* const unit : *ResolveCommandIssueCursorEntities(*helper)) {
      const RUnitBlueprint* const blueprint = GetIUnitBridge(unit)->GetBlueprint();

      if (assistingCategory.ContainsBit(blueprint->mBlueprintOrdinal) && orderedBlueprint != nullptr) {
        // How much of the job is left is read off whatever this unit is
        // currently working on, and only while it is working on *this* order -
        // an engineer queued to help later must not shorten the estimate.
        if (UserEntity* const workTarget = ResolveUnitFocusEntity(unit); workTarget != nullptr) {
          if (ResolveUserUnitFrontCommandIssueHelper(unit->GetCommandQueue()) == helper) {
            const float maxHealth = workTarget->mVariableData.mMaxHealth;
            if (maxHealth > 0.0f) {
              const float remaining = 1.0f - (workTarget->mVariableData.mHealth / maxHealth);
              if (remainingWorkFraction > remaining) {
                remainingWorkFraction = remaining;
              }
            }
          }
        }

        // Rates add as reciprocals: each assister contributes 1/buildTime, and
        // the combined rate is what the remaining fraction is divided by below.
        try {
          LuaPlus::LuaObject luaBlueprint = orderedBlueprint->GetLuaBlueprint(state);
          const auto buildRate = static_cast<float>(getConstructEconomyModel.Call_UserunitObject_Num(
            unit != nullptr ? &unit->mLuaObj : nullptr, luaBlueprint["Economy"]
          ));
          if (buildRate > 0.0f) {
            combinedBuildRate += 1.0f / buildRate;
          }
        } catch (const std::exception& exception) {
          scfa::Warnf("Failed to estimate work time: %s", exception.what());
        }
      }
    }

    if (combinedBuildRate <= 0.0f) {
      return 0;
    }

    return static_cast<std::int32_t>((remainingWorkFraction * kCommandGraphTicksPerSecond) / combinedBuildRate);
  }

  /**
   * Bridge for `moho::DrawAllUnitSkirts`: resolves the world position a pending
   * command-issue helper is anchored at.
   */
  moho::math::Vector3f ResolveCommandIssueHelperAnchorPosition(
    UserCommandIssueHelper& helper
  )
  {
    moho::math::Vector3f out{};
    (void)ResolveCommandIssueTargetPosition(&out, helper);
    return out;
  }

  /**
   * Looks the dragged command up in the session's command manager; a command with no live helper (already retired) is
   * left alone.
   */
  void ReanchorCommandGraphDrawNode(
    UICommandGraph& graph,
    const CmdId cmdId
  )
  {
    CommandManager* const commandManager = graph.mSession->mCommandManager;

    UserCommandIssueHelper* helper = nullptr;
    if (const auto found = commandManager->mCommands.find(cmdId); found != commandManager->mCommands.end()) {
      helper = found->second;
    }
    if (helper == nullptr) {
      return;
    }

    // Same keying convention as ProcessCommandDrag's own note: mMapAB0's
    // draw-node hash is keyed by the helper's own pointer identity.

    if (graph.mMapAB0.count(helper) != 0) {
      UICommandGraph::UICommandGraphDrawNode* const drawNode = &graph.mMapAB0[helper];

      drawNode->mPositionSum = ResolveCommandIssueHelperAnchorPosition(*helper);
      drawNode->mWeight = 1.0f;
      drawNode->mHasResolvedPosition = 0u;
    }
  }

  /**
   * Not a distinct binary function - promotes the file-private `ResolveCommandIssueTargetPosition` so
   * `UICommandGraph::DrawPositionNodeMesh` (a different TU) can resolve a command's world-space anchor.
   */
  moho::math::Vector3f ResolveCommandGraphAnchorWorldPosition(
    UserCommandIssueHelper& helper
  ) noexcept
  {
    moho::math::Vector3f position{};
    (void)ResolveCommandIssueTargetPosition(&position, helper);
    return position;
  }

  UserTarget CommandTarget(
    const UserCommandIssueHelper& helper
  )
  {
    return ResolveCommandIssueTarget(helper);
  }

  /**
   * Finds-or-creates the `{fromNode, toNode}` edge in `graph.mMapC` (`EdgeMap::operator[]`), and on first touch wires
   * its `mFromNode`/`mToNode`, appends it into both endpoints' dword lanes (`fromNode.mLaneB`, `toNode.mLaneA`).
   */
  void LinkCommandGraphEdge(
    UICommandGraph::UICommandGraphDrawNode& toNode,
    UICommandGraph::UICommandGraphDrawNode& fromNode,
    UICommandGraph& graph,
    const bool forceHighlight
  )
  {
    UICommandGraph::CommandGraphEdge* const edge = &graph.mMapC[UICommandGraph::DrawNodePair{&fromNode, &toNode}];

    if (edge->mToNode == nullptr) {
      edge->mFromNode = &fromNode;
      edge->mToNode = &toNode;

      // `fastvector_n<CommandGraphEdge*, 2>::push_back` on both endpoints.
      fromNode.mLaneB.push_back(edge);
      toNode.mLaneA.push_back(edge);

      auto* const helper = toNode.mHelperLink.GetObjectPtr();
      const auto commandType = ResolveCommandIssueHelperCommandType(*helper);
      const UICommandGraph::CommandGraphNode& style = graph.mNodes[static_cast<std::size_t>(commandType)];

      const std::shared_ptr<ID3DTextureSheet>& texture = style.mOrderlineTexture;
      if (texture) {
        fa::vector<UICommandGraph::CommandGraphEdge*>& bucket =
          UICommandGraph::FindOrInsertCommandGraphBucket(graph.mCommandGraphTree, texture);
        bucket.push_back(edge);
      }
    }

    ++edge->mTouchCount;
    edge->mForceHighlightStyle = forceHighlight;

    const auto cached = graph.mMapD.find(edge->mTouchCount);
    float width;
    if (cached == graph.mMapD.end()) {
      const LuaPlus::LuaObject waypointModule = SCR_Import(g_UIManager->mLuaState, "/lua/ui/game/commandwaypoint.lua");
      LuaPlus::LuaFunction<float> calculateWaypointLineWidth{waypointModule["CalculateWaypointLineWidth"]};
      width = calculateWaypointLineWidth(edge->mTouchCount);

      graph.mMapD.insert(std::make_pair(edge->mTouchCount, width));
    } else {
      width = cached->second;
    }
    edge->mBaseWidth = width;
  }

  /**
   * The command-graph rebuild frontier: `CreateMeshes`'s chain calls this. Folds one entity's command queue into the
   * graph: walks the queue's resolved command-issue helpers, finds-or-creates a draw node per command.
   */
  void AddCommandQueueToCommandGraph(
    UserEntity& entity,
    UICommandGraph& graph,
    UserCommandQueue* const queue
  )
  {
    if (queue == nullptr) {
      return;
    }

    // That accessor answers `primaryLinks` while no issue is pending and only
    // falls back to the rebuilt `resolvedLinks` view when the pending-issue
    // ring has something in it. Reading `resolvedLinks` directly, as this did,
    // sees an empty run in the steady state, so no unit ever contributed a node
    // and the whole shift-held command graph drew nothing.
    auto* const queueLinks = GetUserUnitManagerQueueLinks(queue);
    if (queueLinks == nullptr || queueLinks->empty()) {
      return;
    }

    UserUnit* const asUnit = entity.IsUserUnit();
    IUnit* const iunit = asUnit != nullptr ? GetIUnitBridge(asUnit) : nullptr;
    if (asUnit != nullptr && iunit != nullptr && iunit->IsUnitState(UNITSTATE_BeingUpgraded)) {
      return;
    }

    // Queue-head node: keyed by the first resolved link's helper pointer,
    // accumulates every unit sharing this queue's centroid.
    UICommandGraph::UICommandGraphDrawNode* queueHeadNode = &graph.mMapAB1[queueLinks->front().GetObjectPtr()];
    queueHeadNode->mPositionSum.x += entity.mVariableData.mCurTransform.pos_.x;
    queueHeadNode->mPositionSum.y += entity.mVariableData.mCurTransform.pos_.y;
    queueHeadNode->mPositionSum.z += entity.mVariableData.mCurTransform.pos_.z;
    queueHeadNode->mWeight += 1.0f;

    UserEntity* const hoveredEntity = graph.mSession->GetHoveredUserEntity();
    UserUnit* const hoveredUnit = hoveredEntity != nullptr ? hoveredEntity->IsUserUnit() : nullptr;

    // Pre-scan: does any queued command's entities-under-cursor set contain
    // the hovered entity, or does any command's id match the session's
    // currently-highlighted command? Either forces every edge in this
    // queue's chain to render highlighted, until the matching command is
    // reached.
    bool anyHighlight = false;
    for (const WeakPtr<UserCommandIssueHelper>& link : *queueLinks) {
      UserCommandIssueHelper* const helper = link.GetObjectPtr();
      if (helper == nullptr) {
        continue;
      }

      if (hoveredUnit != nullptr) {
        WeakSet<UserUnit>* const cursorEntities = ResolveCommandIssueCursorEntities(*helper);
        if (cursorEntities->Find(hoveredUnit) != cursorEntities->end()) {
          anyHighlight = true;
          break;
        }
      }
      if (helper->mConstantData.cmd == graph.mSession->mCursorInfo.mIsDragger) {
        anyHighlight = true;
        break;
      }
    }

    // Command types this graph never draws an order node for.
    constexpr std::uint64_t kExcludedCommandTypeMask = 0x2D80000EAULL;

    UICommandGraph::UICommandGraphDrawNode* previousNode = queueHeadNode;
    std::int32_t previousCommandType = 0;
    UICommandGraph::UICommandGraphDrawNode* anchorNode = nullptr;

    for (const WeakPtr<UserCommandIssueHelper>& link : *queueLinks) {
      UserCommandIssueHelper* const helper = link.GetObjectPtr();
      if (helper == nullptr) {
        continue;
      }

      const auto commandType = ResolveCommandIssueHelperCommandType(*helper);
      const std::uint64_t typeBit = std::uint64_t{1} << std::to_underlying(commandType);
      if ((typeBit & kExcludedCommandTypeMask) != 0u) {
        continue;
      }

      UICommandGraph::UICommandGraphDrawNode* const currentNode = &graph.mMapAB0[helper];

      if (!currentNode->mHelperLink.HasValue()) {
        // First touch: publish the command id, join the owning helper's
        // draw-node chain, and seed the node's own anchor position/weight
        // from the helper's command history.
        currentNode->mCommandId = static_cast<CmdId>(helper->mConstantData.cmd);
        currentNode->mHelperLink.ResetFromObject(helper);
        currentNode->mPositionSum = ResolveCommandGraphAnchorWorldPosition(*helper);
        currentNode->mWeight = 1.0f;
      }

      currentNode->mIsChainBoundary = 0u;
      if (previousCommandType != 0 && previousCommandType != std::to_underlying(commandType)) {
        previousNode->mIsChainBoundary = 1u;
      }
      previousCommandType = std::to_underlying(commandType);

      const float invWeight = 1.0f / previousNode->mWeight;
      currentNode->mPreviousCentroid.x = previousNode->mPositionSum.x * invWeight;
      currentNode->mPreviousCentroid.y = previousNode->mPositionSum.y * invWeight;
      currentNode->mPreviousCentroid.z = previousNode->mPositionSum.z * invWeight;

      if (anchorNode == nullptr) {
        switch (commandType) {
        case EUnitCommandType::UNITCOMMAND_Attack:
        case EUnitCommandType::UNITCOMMAND_FormAttack: {
          // The transient target is released at the end of this full
          // expression, before the kind test.
          const bool targetsGround = ResolveCommandIssueTarget(*helper).targetType == UserTargetType::Position;
          if (targetsGround) {
            anchorNode = currentNode;
          }
          break;
        }
        case EUnitCommandType::UNITCOMMAND_Guard:
        case EUnitCommandType::UNITCOMMAND_Patrol:
        case EUnitCommandType::UNITCOMMAND_FormPatrol:
          anchorNode = currentNode;
          break;
        default:
          break;
        }
      }

      if (anyHighlight && helper->mConstantData.cmd == graph.mSession->mCursorInfo.mIsDragger) {
        anyHighlight = false;
      }
      LinkCommandGraphEdge(*currentNode, *previousNode, graph, anyHighlight);

      previousNode = currentNode;
    }

    previousNode->mIsChainBoundary = 1u;
    if (anchorNode != nullptr && anchorNode != previousNode) {
      LinkCommandGraphEdge(*anchorNode, *previousNode, graph, anyHighlight);
    }
  }

  namespace
  {
    /**
     * Added in our engine implementation (`ui_TransportPreOrders`): ghost meshes of pre-ordered buildings,
     * keyed by command id.
     */
    std::unordered_map<std::uint64_t, std::shared_ptr<MeshInstance>> sPreOrderGhostMeshes;

    [[nodiscard]] std::unordered_map<std::int32_t, std::uint32_t> BuildPreOrderCommandUnitCounts()
    {
      std::unordered_map<std::int32_t, std::uint32_t> counts;
      for (const auto& entry : UserUnit::GetAllTransportPreOrders()) {
        for (const SSTICommandIssueData& order : entry.second) {
          if (order.nextCommandId > 0) {
            ++counts[order.nextCommandId];
          }
        }
      }
      return counts;
    }

    [[nodiscard]] moho::math::Vector3f ResolvePreOrderStartPosition(
      const UserEntity& entity,
      UserUnit& unit
    )
    {
      if (unit.HasSelectionBracketPositionOverride()) {
        return unit.GetSelectionBracketPositionOverride();
      }
      if (UserEntity* const parent = unit.GetAttachmentParent(); parent != nullptr) {
        if (UserUnit* const transport = parent->IsUserUnit(); transport != nullptr) {
          if (
            const UserCommandIssueHelper* const anchorHelper = GetLastQueuedUserCommandAnchor(transport);
            anchorHelper != nullptr
          ) {
            return ResolveCommandGraphAnchorWorldPosition(const_cast<UserCommandIssueHelper&>(*anchorHelper));
          }
        }
      }
      // Added in our engine implementation (`ui_QueueOverDying`): a held order comes after those the simulation has.
      if (unit.HoldsOrders()) {
        if (const UserCommandIssueHelper* const last = GetLastQueuedUserCommandAnchor(&unit); last != nullptr) {
          return ResolveCommandGraphAnchorWorldPosition(const_cast<UserCommandIssueHelper&>(*last));
        }
      }
      return entity.mVariableData.mCurTransform.pos_;
    }

    template <typename WidthMapT>
    [[nodiscard]] float ResolvePreOrderLineBaseWidth(
      WidthMapT& widthCache,
      const std::uint32_t touchCount
    )
    {
      const std::uint32_t clampedCount = touchCount > 0u ? touchCount : 1u;
      const auto cached = widthCache.find(clampedCount);
      if (cached != widthCache.end()) {
        return cached->second;
      }

      float width = 1.0f;
      if (g_UIManager != nullptr && g_UIManager->mLuaState != nullptr) {
        const LuaPlus::LuaObject waypointModule =
          SCR_Import(g_UIManager->mLuaState, "/lua/ui/game/commandwaypoint.lua");
        if (!waypointModule.IsNil()) {
          LuaPlus::LuaFunction<float> calculateWaypointLineWidth{waypointModule["CalculateWaypointLineWidth"]};
          width = calculateWaypointLineWidth(clampedCount);
          widthCache.insert(std::make_pair(clampedCount, width));
        }
      }
      return width;
    }
  } // namespace

  void UICommandGraph::ClearPreOrderGhostMeshes()
  {
    sPreOrderGhostMeshes.clear();
  }

  void UICommandGraph::DrawPreOrderLines(
    const GeomCamera3& camera,
    CD3DPrimBatcher& batcher,
    const std::int32_t tick,
    const float tickFraction,
    const bool isGlow
  )
  {
    if (!UserUnit::HasAnyTransportPreOrders()) {
      return;
    }

    const std::unordered_map<std::int32_t, std::uint32_t> commandUnitCounts = BuildPreOrderCommandUnitCounts();
    const CmdId hoveredCommandId = (mSession != nullptr) ? mSession->GetCursorInfo().mIsDragger : -1;
    std::unordered_set<std::uint64_t> drawnChainEdges;

    for (const auto& entry : UserUnit::GetAllTransportPreOrders()) {
      const auto& orders = entry.second;
      if (orders.empty()) {
        continue;
      }
      UserEntity* const entity = mSession->LookupEntityId(static_cast<EntId>(entry.first));
      if (entity == nullptr) {
        continue;
      }
      UserUnit* const unit = entity->IsUserUnit();
      if (unit == nullptr) {
        continue;
      }

      const bool isSelected = (mSession->mSelection.Find(entity) != mSession->mSelection.end());
      const bool shiftDown = MAUI_KeyIsDown(MKEY_SHIFT);
      if (!isSelected && !shiftDown) {
        continue;
      }

      moho::math::Vector3f prevPos = ResolvePreOrderStartPosition(*entity, *unit);
      std::int32_t prevCommandId = -1;

      for (std::size_t orderIndex = 0; orderIndex < orders.size(); ++orderIndex) {
        const SSTICommandIssueData& order = orders[orderIndex];
        const auto commandType = order.mCommandType;
        if (static_cast<std::size_t>(commandType) >= std::size(mNodes)) {
          continue;
        }
        const CommandGraphNode& node = mNodes[static_cast<std::size_t>(commandType)];

        moho::math::Vector3f targetPos = order.mTarget.mPos;
        if (order.mTarget.mType == EAiTargetType::AITARGET_Entity) {
          if (UserEntity* const targetEnt = mSession->LookupEntityId(static_cast<EntId>(order.mTarget.mEntityId))) {
            const UserUnit* const targetUnit = targetEnt->IsUserUnit();
            if (targetUnit != nullptr && targetUnit->HasSelectionBracketPositionOverride()) {
              targetPos = targetUnit->GetSelectionBracketPositionOverride();
            } else {
              targetPos = targetEnt->mVariableData.mCurTransform.pos_;
            }
          }
        }

        // Deduplicate shared chain segments (orderIndex > 0) across squad cargo units
        // while keeping each unit's own first segment from its hologram to orders[0].
        if (orderIndex > 0 && prevCommandId > 0 && order.nextCommandId > 0) {
          const std::uint64_t edgeKey = (static_cast<std::uint64_t>(static_cast<std::uint32_t>(prevCommandId)) << 32) |
            static_cast<std::uint32_t>(order.nextCommandId);
          if (!drawnChainEdges.insert(edgeKey).second) {
            prevPos = targetPos;
            prevCommandId = order.nextCommandId;
            continue;
          }
        }

        const float segmentLength = std::sqrt(
          ((targetPos.x - prevPos.x) * (targetPos.x - prevPos.x) +
           (targetPos.y - prevPos.y) * (targetPos.y - prevPos.y)) +
          (targetPos.z - prevPos.z) * (targetPos.z - prevPos.z)
        );
        if (segmentLength < 1e-4f) {
          prevPos = targetPos;
          prevCommandId = order.nextCommandId;
          continue;
        }

        const std::shared_ptr<ID3DTextureSheet>& texture = node.mOrderlineTexture;
        if (texture) {
          batcher.SetTexture(texture);
        }

        const bool isHighlighted = (order.nextCommandId > 0 && order.nextCommandId == hoveredCommandId);
        std::uint32_t color;
        float glow;
        if (isHighlighted) {
          color = node.mOrderlineHighlightColor;
          glow = node.mOrderlineHighlightGlow;
        } else if (isSelected) {
          color = node.mOrderlineSelectedColor;
          glow = node.mOrderlineSelectedGlow;
        } else {
          color = node.mOrderlineColor;
          glow = node.mOrderlineGlow;
        }
        if (isGlow) {
          color = (color & 0x00FFFFFFu) | (static_cast<std::uint32_t>(static_cast<std::uint8_t>(glow * 255.0f)) << 24);
        }

        std::uint32_t touchCount = 1u;
        if (orderIndex > 0 && order.nextCommandId > 0) {
          if (const auto countIt = commandUnitCounts.find(order.nextCommandId); countIt != commandUnitCounts.end()) {
            touchCount = countIt->second;
          }
        }
        const float baseWidth = ResolvePreOrderLineBaseWidth(mMapD, touchCount);
        const float widthFromDepth = camera.viewport.ProjectViewportWidthRow2(prevPos) * 2.0f;
        const float widthToDepth = camera.viewport.ProjectViewportWidthRow2(targetPos) * 2.0f;
        const float width = (baseWidth + std::max(widthFromDepth, widthToDepth)) * ui_WaypointLineScale;

        moho::math::Vector3f direction{targetPos.x - prevPos.x, targetPos.y - prevPos.y, targetPos.z - prevPos.z};
        direction.Normalize();

        const float smoothRadius = std::min(segmentLength * 0.25f, ui_CurveSmoothness * width);

        const float uStart = 1.0f - fa::fmod((static_cast<double>(tick) + tickFraction) * node.mOrderlineAnimRate, 1.0);

        EmitHermiteRibbonSegments(
          batcher,
          prevPos,
          targetPos,
          moho::math::Vector3f{direction.x * smoothRadius, direction.y * smoothRadius, direction.z * smoothRadius},
          moho::math::Vector3f{direction.x * smoothRadius, direction.y * smoothRadius, direction.z * smoothRadius},
          width,
          color,
          uStart,
          node.mOrderlineAspectRatio
        );

        prevPos = targetPos;
        prevCommandId = order.nextCommandId;
      }
    }
  }

  void UICommandGraph::DrawPreOrderWaypointMarkers(
    const GeomCamera3& camera,
    CD3DPrimBatcher& batcher
  ) const
  {
    if (!UserUnit::HasAnyTransportPreOrders()) {
      return;
    }

    const std::unordered_map<std::int32_t, std::uint32_t> commandUnitCounts = BuildPreOrderCommandUnitCounts();
    const CmdId hoveredCommandId = (mSession != nullptr) ? mSession->GetCursorInfo().mIsDragger : -1;
    std::unordered_set<std::int32_t> drawnCommandIds;

    for (const auto& entry : UserUnit::GetAllTransportPreOrders()) {
      const auto& orders = entry.second;
      if (orders.empty()) {
        continue;
      }
      UserEntity* const entity = mSession->LookupEntityId(static_cast<EntId>(entry.first));
      if (entity == nullptr) {
        continue;
      }
      const UserUnit* const unit = entity->IsUserUnit();
      if (unit == nullptr) {
        continue;
      }

      const bool isSelected = (mSession->mSelection.Find(entity) != mSession->mSelection.end());
      const bool shiftDown = MAUI_KeyIsDown(MKEY_SHIFT);
      if (!isSelected && !shiftDown) {
        continue;
      }

      for (const SSTICommandIssueData& order : orders) {
        if (order.nextCommandId > 0 && !drawnCommandIds.insert(order.nextCommandId).second) {
          continue;
        }
        const auto commandType = order.mCommandType;
        if (static_cast<std::size_t>(commandType) >= std::size(mNodes)) {
          continue;
        }
        const CommandGraphNode& node = mNodes[static_cast<std::size_t>(commandType)];

        std::shared_ptr<CD3DBatchTexture> texture = node.mWaypointTexture;
        if (!texture) {
          texture = CD3DBatchTexture::FromSolidColor(0xFF30F030u);
        }
        batcher.SetTexture(texture);

        moho::math::Vector3f targetPos = order.mTarget.mPos;
        if (order.mTarget.mType == EAiTargetType::AITARGET_Entity) {
          if (UserEntity* const targetEnt = mSession->LookupEntityId(static_cast<EntId>(order.mTarget.mEntityId))) {
            const UserUnit* const targetUnit = targetEnt->IsUserUnit();
            if (targetUnit != nullptr && targetUnit->HasSelectionBracketPositionOverride()) {
              targetPos = targetUnit->GetSelectionBracketPositionOverride();
            } else {
              targetPos = targetEnt->mVariableData.mCurTransform.pos_;
            }
          }
        }

        const bool isHighlighted = (order.nextCommandId > 0 && order.nextCommandId == hoveredCommandId);
        std::uint32_t color;
        float styleScale;
        if (isHighlighted) {
          color = node.mWaypointHighlightColor;
          styleScale = node.mWaypointHighlightScale;
        } else if (isSelected) {
          color = node.mWaypointSelectedColor;
          styleScale = node.mWaypointSelectedScale;
        } else {
          color = node.mWaypointColor;
          styleScale = node.mWaypointScale;
        }

        std::uint32_t touchCount = 1u;
        if (order.nextCommandId > 0) {
          if (const auto countIt = commandUnitCounts.find(order.nextCommandId); countIt != commandUnitCounts.end()) {
            touchCount = countIt->second;
          }
        }
        const std::uint32_t maxNodeUnits =
          (ui_CommandGraphMaxNodeUnits > 0) ? static_cast<std::uint32_t>(ui_CommandGraphMaxNodeUnits) : 1u;
        const float unitCountScale = std::sqrt(static_cast<float>(std::min(touchCount, maxNodeUnits)));

        const float depthW = camera.viewport.ProjectViewportWidthRow2(targetPos);
        const float screenSize =
          std::clamp((unitCountScale * styleScale) / depthW, ui_MinWaypointSize, ui_MaxWaypointSize);
        const float size = screenSize * depthW;

        const CD3DPrimBatcher::Vertex topLeft{targetPos.x - size, targetPos.y, targetPos.z + size, color, 0.0f, 1.0f};
        const CD3DPrimBatcher::Vertex topRight{targetPos.x - size, targetPos.y, targetPos.z - size, color, 0.0f, 0.0f};
        const CD3DPrimBatcher::Vertex bottomRight{
          targetPos.x + size, targetPos.y, targetPos.z - size, color, 1.0f, 0.0f
        };
        const CD3DPrimBatcher::Vertex bottomLeft{
          targetPos.x + size, targetPos.y, targetPos.z + size, color, 1.0f, 1.0f
        };
        batcher.DrawQuad(topLeft, topRight, bottomRight, bottomLeft);
      }
    }
  }

  void UICommandGraph::UpdatePreOrderBuildMeshes()
  {
    if (!UserUnit::HasAnyTransportPreOrders()) {
      sPreOrderGhostMeshes.clear();
      return;
    }

    if (mSession == nullptr || mSession->mRules == nullptr) {
      return;
    }

    constexpr std::int32_t kPreviewCreateColor = static_cast<std::int32_t>(0xFF00FF00u);
    constexpr std::int32_t kPreviewTranslucentGreen = static_cast<std::int32_t>(0x8000D800u);
    constexpr std::int32_t kPreviewTranslucentRed = static_cast<std::int32_t>(0x80D80000u);

    const bool shiftDown = MAUI_KeyIsDown(MKEY_SHIFT);
    std::unordered_set<std::uint64_t> activeKeys;

    for (const auto& entry : UserUnit::GetAllTransportPreOrders()) {
      const auto& orders = entry.second;
      if (orders.empty()) {
        continue;
      }
      UserEntity* const entity = mSession->LookupEntityId(static_cast<EntId>(entry.first));
      if (entity == nullptr) {
        continue;
      }
      const bool isSelected = (mSession->mSelection.Find(entity) != mSession->mSelection.end());
      if (!isSelected && !shiftDown) {
        continue;
      }

      for (std::size_t i = 0; i < orders.size(); ++i) {
        const SSTICommandIssueData& order = orders[i];
        if (order.mCommandType != EUnitCommandType::UNITCOMMAND_BuildMobile) {
          continue;
        }

        const RUnitBlueprint* unitBlueprint = nullptr;
        if (order.mBlueprint != nullptr) {
          unitBlueprint = order.mBlueprint->IsUnitBlueprint();
        }
        if (unitBlueprint == nullptr) {
          continue;
        }

        const std::uint64_t key = (order.nextCommandId > 0)
          ? static_cast<std::uint64_t>(order.nextCommandId)
          : ((static_cast<std::uint64_t>(entry.first) << 32) | static_cast<std::uint64_t>(i));

        if (activeKeys.find(key) != activeKeys.end()) {
          continue;
        }
        activeKeys.insert(key);

        moho::math::Quaternionf orientation = order.mOri;
        if (
          std::abs(orientation.w) < 1e-4f && std::abs(orientation.x) < 1e-4f && std::abs(orientation.y) < 1e-4f &&
          std::abs(orientation.z) < 1e-4f
        ) {
          orientation = moho::math::Quaternionf{1.0f, 0.0f, 0.0f, 0.0f};
        }
        const VTransform stance{order.mTarget.mPos, orientation};

        const SCoordsVec2 buildPos{order.mTarget.mPos.x, order.mTarget.mPos.z};
        SOccupationResult buildInfo{};
        const bool canBuild = USERUNIT_CanBeBuiltAt(
          *mSession, unitBlueprint, buildPos, false, &buildInfo, nullptr, order.nextCommandId, order.nextCommandId
        );
        const std::int32_t previewColor = canBuild ? kPreviewTranslucentGreen : kPreviewTranslucentRed;

        auto it = sPreOrderGhostMeshes.find(key);
        if (it != sPreOrderGhostMeshes.end() && it->second != nullptr) {
          it->second->color = previewColor;
          it->second->SetStance(stance, stance);
          it->second->Cull(false);
          continue;
        }

        RMeshBlueprint* const meshBlueprint = mSession->mRules->GetMeshBlueprint(unitBlueprint->Display.MeshBlueprint);
        if (meshBlueprint == nullptr || meshBlueprint->mLods.begin() == meshBlueprint->mLods.end()) {
          continue;
        }

        const float uniformScale = unitBlueprint->Display.UniformScale;
        const moho::math::Vector3f previewScale{uniformScale, uniformScale, uniformScale};
        const RMeshBlueprintLOD* const lod = meshBlueprint->mLods.begin();

        const std::shared_ptr<MeshMaterial> material = MeshMaterial::Create(
          fa::string("UnitPlace"),
          lod->mAlbedoName,
          lod->mNormalsName,
          lod->mSpecularName,
          fa::string(),
          fa::string(),
          nullptr
        );

        MeshInstance* const meshInstance = MeshRenderer::GetInstance()->CreateMeshInstance(
          mSession->mGameTick, kPreviewCreateColor, meshBlueprint, previewScale, false, material
        );
        if (meshInstance != nullptr) {
          // Freed only while the renderer lives, as `CUIWorldMesh` does: the instance unregisters from it.
          std::shared_ptr<MeshInstance> meshPtr(meshInstance, [](MeshInstance* const instance) {
            if (MeshRenderer::GetInstance() != nullptr) {
              delete instance;
            }
          });
          meshPtr->color = previewColor;
          meshPtr->SetStance(stance, stance);
          sPreOrderGhostMeshes[key] = meshPtr;
        }
      }
    }

    for (auto it = sPreOrderGhostMeshes.begin(); it != sPreOrderGhostMeshes.end();) {
      if (activeKeys.find(it->first) == activeKeys.end()) {
        it = sPreOrderGhostMeshes.erase(it);
      } else {
        ++it;
      }
    }
  }

  void UICommandGraph::DrawPreOrderSkirts(
    const GeomCamera3& camera,
    CD3DPrimBatcher& batcher
  )
  {
    UpdatePreOrderBuildMeshes();

    if (!UserUnit::HasAnyTransportPreOrders()) {
      return;
    }

    if (mSession == nullptr || mSession->mWldMap == nullptr || mSession->mWldMap->mTerrainRes == nullptr) {
      return;
    }

    CHeightField* const heightField = mSession->mWldMap->mTerrainRes->GetHeightField();
    const bool shiftDown = MAUI_KeyIsDown(MKEY_SHIFT);
    std::unordered_set<std::int32_t> drawnSkirts;

    for (const auto& entry : UserUnit::GetAllTransportPreOrders()) {
      const auto& orders = entry.second;
      if (orders.empty()) {
        continue;
      }
      UserEntity* const entity = mSession->LookupEntityId(static_cast<EntId>(entry.first));
      if (entity == nullptr) {
        continue;
      }
      const bool isSelected = (mSession->mSelection.Find(entity) != mSession->mSelection.end());
      if (!isSelected && !shiftDown) {
        continue;
      }

      for (const SSTICommandIssueData& order : orders) {
        if (order.nextCommandId > 0 && !drawnSkirts.insert(order.nextCommandId).second) {
          continue;
        }
        if (order.mCommandType != EUnitCommandType::UNITCOMMAND_BuildMobile || order.mBlueprint == nullptr) {
          continue;
        }

        const RUnitBlueprint* const unitBlueprint = order.mBlueprint->IsUnitBlueprint();
        if (unitBlueprint == nullptr) {
          continue;
        }

        constexpr std::uint32_t kPreviewSkirtGreen = 0xD800D800u;
        constexpr std::uint32_t kPreviewSkirtRed = 0xD8D80000u;

        const SCoordsVec2 buildPos{order.mTarget.mPos.x, order.mTarget.mPos.z};
        SOccupationResult buildInfo{};
        const bool canBuild = USERUNIT_CanBeBuiltAt(
          *mSession, unitBlueprint, buildPos, false, &buildInfo, nullptr, order.nextCommandId, order.nextCommandId
        );
        const std::uint32_t skirtColor = canBuild ? kPreviewSkirtGreen : kPreviewSkirtRed;
        DrawUnitSkirt(heightField, unitBlueprint, camera, order.mTarget.mPos, mSession, &batcher, skirtColor);
      }
    }
  }

  /**
   * Peeks at the command graph - `GetCommandGraph(false)`, so this never creates one - and draws its mesh when one is
   * alive, releasing the temporary afterwards.
   */
  void CWldSession::RenderCommandGraph(
    const GeomCamera3& camera,
    CD3DPrimBatcher* const batcher,
    const std::int32_t gameTick,
    const float tickFraction
  )
  {
    if (const std::shared_ptr<UICommandGraph> graph = GetCommandGraph(false)) {
      graph->DrawCommandGraphMesh(camera, *batcher, gameTick, tickFraction);
    }
  }

  /**
   * Added in our engine implementation (`ui_TransportPreOrders`): draws only the transport pre-orders - their order
   * lines, waypoint markers and building skirts.
   */
  void UICommandGraph::DrawPreOrderGraphOnly(
    const GeomCamera3& camera,
    CD3DPrimBatcher& batcher,
    const std::int32_t tick,
    const float tickFraction
  )
  {
    batcher.Flush();
    (void)batcher.Setup("TCommand");
    batcher.SetViewProjMatrix(camera);
    DrawPreOrderLines(camera, batcher, tick, tickFraction, /*isGlow=*/false);
    batcher.Flush();

    (void)batcher.Setup("TCommandGlow");
    batcher.SetViewProjMatrix(camera);
    DrawPreOrderLines(camera, batcher, tick, tickFraction, /*isGlow=*/true);
    batcher.Flush();

    (void)batcher.Setup("TAlphaBlendLinearSampleNoDepth");
    DrawPreOrderWaypointMarkers(camera, batcher);
    batcher.Flush();

    (void)batcher.Setup("TAlphaBlendLinearSample");
    batcher.SetTexture(CD3DBatchTexture::FromSolidColor(0xFFFFFFFFu));
    DrawPreOrderSkirts(camera, batcher);
    batcher.Flush();
  }

  namespace
  {
    /**
     * Added in our engine implementation (`ui_TransportPreOrders`): the pre-order-only graph, built
     * on first use for the session that draws it and dropped once no pre-order is left.
     */
    std::shared_ptr<UICommandGraph> sPreOrderGraph;
    CWldSession* sPreOrderGraphSession = nullptr;
  } // namespace

  void UICommandGraph::RenderPreOrdersAlone(
    CWldSession& session,
    const GeomCamera3& camera,
    CD3DPrimBatcher& batcher,
    const std::int32_t tick,
    const float tickFraction
  )
  {
    if (!sPreOrderGraph || sPreOrderGraphSession != &session) {
      sPreOrderGraph = std::make_shared<UICommandGraph>(&session, PreOrdersOnlyTag{});
      sPreOrderGraphSession = &session;
    }
    sPreOrderGraph->DrawPreOrderGraphOnly(camera, batcher, tick, tickFraction);
  }

  void UICommandGraph::ReleasePreOrderGraph()
  {
    sPreOrderGraph.reset();
    sPreOrderGraphSession = nullptr;
  }

  /**
   * Added in our engine implementation (`ui_TransportPreOrders`): the transport pre-orders
   * alone, without Shift.
   */
  void CWldSession::RenderPreOrderGraph(
    const GeomCamera3& camera,
    CD3DPrimBatcher* const batcher,
    const std::int32_t gameTick,
    const float tickFraction
  )
  {
    UICommandGraph::RenderPreOrdersAlone(*this, camera, *batcher, gameTick, tickFraction);
  }

  void CWldSession::ReleasePreOrderGraph()
  {
    UICommandGraph::ReleasePreOrderGraph();
  }
} // namespace moho
