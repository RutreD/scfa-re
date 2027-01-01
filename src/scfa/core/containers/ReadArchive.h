// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iosfwd>

#include "ArchiveSerialization.h"
#include <memory>
#include "legacy/containers/Vector.h"
#include "moho/path/PathTables.h" // PathQueue::Impl is nested, so the enclosing class must be complete

namespace fa
{
  struct string;
}

namespace LuaPlus
{
  class LuaState;
}

struct lua_State;
struct Table;
struct TString;
struct LClosure;
struct Udata;
struct Proto;
struct UpVal;

namespace moho
{
  template <class TEvent>
  class Listener;
  template <class TEvent>
  class ManyToOneListener;
  template <class TEvent>
  class Broadcaster;

  enum EFormationdStatus : std::int32_t;
  enum EAiNavigatorEvent : std::int32_t;
  enum EAiAttackerEvent : std::int32_t;
  enum EAiTransportEvent : std::int32_t;
  enum ECommandEvent : std::int32_t;
  enum EUnitCommandQueueStatus : std::int32_t;
  enum ECollisionBeamEvent : std::int32_t;
  enum EProjectileImpactEvent : std::int32_t;
  enum EAiResult : std::int32_t;
  class HSound;
  class CSndParams;
  struct REntityBlueprint;
  struct RMeshBlueprint;
  struct RUnitBlueprint;
  class RRuleGameRules;
  class ReconBlip;
  class IUnit;
  class CAniPose;
  class CAniActor;
  class IAniManipulator;
  class PathTables;
  class IPathTraveler;
  class Shield;
  class CArmyStats;
  class CArmyStatItem;
  class CAcquireTargetTask;
  class CAiAttackerImpl;
  class CTask;
  class CTaskThread;
  class CSquad;
  struct STaskEventLinkage;
  class StatItem;
  class CEconomy;
  class CEconomyEvent;
  class CCommandDB;
  class CUnitCommand;
  class CDecalBuffer;
  class CDecalHandle;
  class CParticleTexture;
  class EntityDB;
  class Entity;
  class COGrid;
  class CInfluenceMap;
  class STIMap;
  class PathQueue;
  class CEconStorage;
  class CTextureScroller;
  class CAiBrain;
  class CAiPathFinder;
  class CAiPathNavigator;
  class CAiPathSpline;
  class CAiPersonality;
  class CUnitCommandQueue;
  class CUnitMotion;
  class CFireWeaponTask;
  class CRandomStream;
  struct RProjectileBlueprint;
  class IEffect;
  class IEffectManager;
  class IAiAttacker;
  class IAiBuilder;
  class IAiCommandDispatch;
  class IAiFormationDB;
  class IAiNavigator;
  class IAiReconDB;
  class IAiSiloBuild;
  class IAiTransport;
  class IFormationInstance;
  class ISoundManager;
  class Motor;
  class CColPrimitiveBase;
  class IAiSteering;
  class CCommandTask;
  class CIntel;
  class CIntelPosHandle;
  class CTaskStage;
  struct CPathPoint;
  struct CEconRequest;
  struct PositionHistory;
  struct REmitterBlueprint;
  struct RTrailBlueprint;
  struct RUnitBlueprintWeapon;
  struct SPhysConstants;
  struct SPhysBody;
  struct SNavPath;
  class Sim;
  class SimArmy;
  class CPlatoon;
  class Unit;
  class UnitWeapon;
  class EntitySetBase;
} // namespace moho

namespace scfa
{
  class RIndexed;
  class RRef;
  class RType;

  class ReadArchive
  {
  public:
    /**
     * Initializes tracked-type and tracked-pointer tables to empty state and
     * resets the null tracked-pointer sentinel to the reserved ownership lane.
     */
    ReadArchive();

    /**
     * Destroys read-archive bookkeeping state.
     */
    virtual ~ReadArchive();

    virtual void ReadBytes(void*, size_t) = 0;

    virtual void ReadString(fa::string*) = 0;

    virtual void ReadFloat(float*) = 0;

    virtual void ReadUInt64(std::uint64_t*) = 0;

    virtual void ReadInt64(__int64*) = 0;

    virtual void ReadULong(unsigned long*) = 0;

    virtual void ReadLong(long*) = 0;

    virtual void ReadUInt(unsigned int*) = 0;

    virtual void ReadInt(int*) = 0;

    virtual void ReadUShort(unsigned short*) = 0;

    virtual void ReadShort(short*) = 0;

    virtual void ReadUByte(unsigned __int8*) = 0;

    virtual void ReadByte(__int8*) = 0;

    virtual void ReadBool(bool*) = 0;

    /**
     * Releases tracked pointer/type-handle section state.
     */
    virtual void EndSection(bool);

    virtual int NextMarker() = 0;

    /**
     * Added in our engine implementation: the bytes the archive still has, or the largest number when unknown.
     */
    [[nodiscard]] virtual std::uint64_t BytesLeft();

    /**
     * Added in our engine implementation: throws when the archive is too short to hold `count` more items.
     */
    void CheckCount(std::int64_t count);

    /**
     * Added in our engine implementation: a list's length, checked before anything is allocated for it.
     */
    void ReadCount(unsigned int* outCount);

    /**
     * Reads one typed object payload using reflection serializer callbacks.
     */
    void Read(const scfa::RType* type, void* object, const scfa::RRef& ownerRef);

    /**
     * Reads one tracked pointer as a `T*`; defined, with the addresses of
     * its instantiations, after `RType` in scfa/core/reflection/Reflection.h.
     */
    template <class T>
    ReadArchive* ReadPointer(T** outValue, const scfa::RRef* ownerRef);

    /**
     * `ReadPointer` for a pointer whose object the reader takes ownership of.
     */
    template <class T>
    ReadArchive* ReadPointerOwned(T** outValue, const scfa::RRef* ownerRef);

    /**
     * `ReadPointer` into a `boost::shared_ptr<T>`: the pointer becomes shared by the archive, so every other shared
     * read of it hands out the same control block.
     */
    template <class T>
    ReadArchive* ReadPointerShared(std::shared_ptr<T>* outValue, const scfa::RRef* ownerRef);

    /**
     * Reads one tracked pointer lane, enforces `UNOWNED -> SHARED` ownership
     * transition, and upcasts the pointee to `moho::CParticleTexture`.
     */
    ReadArchive* ReadPointer_CParticleTexture(moho::CParticleTexture** outValue, const scfa::RRef* ownerRef);

    /**
     * Reads one tracked pointer lane and upcasts it to `moho::Listener<const moho::SNavPath&>`, throwing
     * `SerializationError` on pointee-type mismatch.
     */
    ReadArchive*
    ReadPointer_Listener_NavPath(moho::Listener<const moho::SNavPath&>** outValue, const scfa::RRef* ownerRef);

    /**
     * Reads one tracked pointer lane, enforces `UNOWNED -> SHARED` ownership
     * transition, and upcasts the pointee to `moho::IFormationInstance`.
     */
    ReadArchive* ReadPointerWeak_IFormationInstance(moho::IFormationInstance** outValue, const scfa::RRef* ownerRef);

    /**
     * Appends one pre-tracked pointer entry for an already-constructed object.
     */
    ReadArchive& TrackPointer(const scfa::RRef& objectRef);

    /**
     * Reads or resolves reflected type/version handle from archive token stream.
     */
    TypeHandle ReadTypeHandle();

  protected:
    fa::vector<TypeHandle> mTypeHandles;
    fa::vector<TrackedPointerInfo> mTrackedPtrs;
    TrackedPointerInfo mNullTrackedPointer;

    friend TrackedPointerInfo& ReadRawPointer(ReadArchive* archive, const RRef& ownerRef);
  };

  /**
   * Repeatedly reads `Listener<const SNavPath&>` pointers from `archive` and relinks each non-null listener node into
   * the intrusive ring immediately before `listHead`.
   */
  void ReadAndLinkNavPathListeners(ReadArchive* archive, void* objectPtr, int version, scfa::RRef* ownerRef);

  /**
   * Creates one file-backed concrete `ReadArchive` for save/load serializers.
   */
  ReadArchive* CreateBinaryReadArchive(const std::shared_ptr<std::FILE>& file);

  /**
   * Creates one stream-backed concrete `ReadArchive` (TextReadArchive) for
   * the Lua-facing `serialize.fromstring` text-deserialization path.
   */
  ReadArchive* CreateTextReadArchive(const std::shared_ptr<std::istream>& stream);
} // namespace scfa
