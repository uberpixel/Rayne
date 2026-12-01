//
//  RNEOSLobbyManager.cpp
//  Rayne-EOS
//
//  Copyright 2021 by Überpixel. All rights reserved.
//  Unauthorized use is punishable by torture, mutilation, and vivisection.
//

#include "RNEOSLobbyManager.h"
#include "RNEOSWorld.h"

#include "RNEOSP2PClient.h"

#include "eos_common.h"
#include "eos_platform_prereqs.h"
#include "eos_sdk.h"

#include "eos_lobby.h"
#include "eos_lobby_types.h"
#include "eos_rtc.h"
#include "eos_rtc_audio.h"
#include "eos_rtc_audio_types.h"

namespace RN
{
	RNDefineMeta(EOSLobbyInfo, Object)
	RNDefineMeta(EOSConnectedLobbyInfo, Object)
	RNDefineMeta(EOSLobbySearchParameter, Object)
	RNDefineMeta(EOSLobbySearchParameterString, EOSLobbySearchParameter)
	RNDefineMeta(EOSLobbyManager, Object)

	EOSLobbyInfo::EOSLobbyInfo() :
		lobbyID(nullptr), lobbyName(nullptr), lobbyLevel(nullptr), lobbyVersion(nullptr), maximumPlayerCount(0), currentPlayerCount(0), lobbyHandle(nullptr), ownerHandle(nullptr), createTimestamp(0)
	{
	}

	EOSLobbyInfo::~EOSLobbyInfo()
	{
		SafeRelease(lobbyID);
		SafeRelease(lobbyName);
		SafeRelease(lobbyLevel);
		SafeRelease(lobbyVersion);
		EOS_LobbyDetails_Release(lobbyHandle);
	}

	EOSConnectedLobbyInfo::EOSConnectedLobbyInfo() :
		_associatedHost(nullptr), _status(Status::Disconnected), _lobbyID(nullptr), _lobbyName(nullptr), _lobbyLevel(nullptr), _lobbyVersion(nullptr), _lobbyDetails(0), _createTimestamp(0), _lobbyHasPassword(false), _isHost(false), _didJoinLobbyCallback(nullptr), _audioBeforeRenderNotificationID(0), _audioBeforeSendNotificationID(0)
	{
	}

	EOSConnectedLobbyInfo::~EOSConnectedLobbyInfo()
	{
		SafeRelease(_lobbyID);
		SafeRelease(_lobbyName);
		SafeRelease(_lobbyLevel);
		SafeRelease(_lobbyVersion);
		
		if(_lobbyDetails) EOS_LobbyDetails_Release(_lobbyDetails);
		
		/*if(_audioBeforeRenderNotificationID != 0)
		{
			EOS_RTCAudio_RemoveNotifyAudioBeforeRender(EOSWorld::GetLo, _audioBeforeRenderNotificationID);
			_audioBeforeRenderNotificationID = 0;
		}
		
		if(_audioBeforeSendNotificationID != 0)
		{
			EOS_RTCAudio_RemoveNotifyAudioBeforeRender(EOSWorld::GetLo, _audioBeforeSendNotificationID);
			_audioBeforeSendNotificationID = 0;
		}*/
	}

	void EOSConnectedLobbyInfo::RetrievePeers()
	{
		RN_ASSERT(_status == Status::Connected, "Cannot retrieve peers: not connected to lobby.");
		EOSWorld *world = EOSWorld::GetInstance();
		if(!world) return;

		EOS_LobbyDetails_GetMemberCountOptions getMemberCountOptions {};
		getMemberCountOptions.ApiVersion = EOS_LOBBYDETAILS_GETMEMBERCOUNT_API_LATEST;
		uint32_t memberCount = EOS_LobbyDetails_GetMemberCount(_lobbyDetails, &getMemberCountOptions);
		_remotePeers.clear();

		for(uint32_t i = 0; i < memberCount; ++i)
		{
			EOS_LobbyDetails_GetMemberByIndexOptions getMemberOptions {};
			getMemberOptions.ApiVersion = EOS_LOBBYDETAILS_GETMEMBERBYINDEX_API_LATEST;
			getMemberOptions.MemberIndex = i;
			EOS_ProductUserId memberId = EOS_LobbyDetails_GetMemberByIndex(_lobbyDetails, &getMemberOptions);

			if(memberId != world->GetUserID())
			{
				_remotePeers.push_back(memberId);
			}
		}
	}
	void EOSConnectedLobbyInfo::AddRemotePeer(EOS_ProductUserId peerID)
	{
		_remotePeers.push_back(peerID);
	}

	void EOSConnectedLobbyInfo::RemoveRemotePeer(EOS_ProductUserId peerID)
	{
		_remotePeers.erase(std::remove(_remotePeers.begin(), _remotePeers.end(), peerID), _remotePeers.end());
	}

	void EOSConnectedLobbyInfo::LeaveLobby()
	{
		if(_status != Status::Connected) return;
		
		EOSWorld::GetInstance()->GetLobbyManager()->RemoveLobbyAudioNotifications(this);
		_status = Status::Disconnecting;

		EOS_HLobby lobbyInterfaceHandle = EOS_Platform_GetLobbyInterface(EOSWorld::GetInstance()->GetPlatformHandle());
		RNInfo("EOS lobby leave requested lobbyID=" << _lobbyID << " isHost=" << _isHost << " cachedRemoteMemberCount=" << _remotePeers.size());

		EOS_Lobby_LeaveLobbyOptions leaveOptions = {0};
		leaveOptions.ApiVersion = EOS_LOBBY_LEAVELOBBY_API_LATEST;
		leaveOptions.LocalUserId = EOSWorld::GetInstance()->GetUserID();
		leaveOptions.LobbyId = _lobbyID->GetUTF8String();
		EOS_Lobby_LeaveLobby(lobbyInterfaceHandle, &leaveOptions, this, EOSLobbyManager::LobbyOnLeaveCallback);

		if(_lobbyDetails)
		{
			EOS_LobbyDetails_Release(_lobbyDetails);
			_lobbyDetails = nullptr;
		}

		_remotePeers.clear();
	}

	void EOSConnectedLobbyInfo::KickFromLobby(EOS_ProductUserId userHandle)
	{
		if(_status != Status::Connected || !_isHost) return;
		
		EOS_Lobby_KickMemberOptions kickOptions = {0};
		kickOptions.ApiVersion = EOS_LOBBY_KICKMEMBER_API_LATEST;
		kickOptions.LocalUserId = EOSWorld::GetInstance()->GetUserID();
		kickOptions.LobbyId = _lobbyID->GetUTF8String();
		kickOptions.TargetUserId = userHandle;
		EOS_HLobby lobbyInterfaceHandle = EOS_Platform_GetLobbyInterface(EOSWorld::GetInstance()->GetPlatformHandle());
		EOS_Lobby_KickMember(lobbyInterfaceHandle, &kickOptions, this, EOSLobbyManager::LobbyOnKickMemberCallback);
	}

	void EOSConnectedLobbyInfo::SetLobbyAttributes(Dictionary *attributes)
	{
		//Can only edit a lobby if connected to it and the owner
		if(_status != Status::Connected || !_isHost) return;

		EOS_Lobby_UpdateLobbyModificationOptions modificationOptions = {0};
		modificationOptions.ApiVersion = EOS_LOBBY_UPDATELOBBYMODIFICATION_API_LATEST;
		modificationOptions.LobbyId = _lobbyID->GetUTF8String();
		modificationOptions.LocalUserId = EOSWorld::GetInstance()->GetUserID();

		EOS_HLobby lobbyInterfaceHandle = EOS_Platform_GetLobbyInterface(EOSWorld::GetInstance()->GetPlatformHandle());
		
		EOS_HLobbyModification modificationHandle;
		if(EOS_Lobby_UpdateLobbyModification(lobbyInterfaceHandle, &modificationOptions, &modificationHandle) != EOS_EResult::EOS_Success)
		{
			RNDebug("Failed creating EOS Lobby modification handle");
			return;
		}

		attributes->Enumerate([&](Object *object, const Object *key, bool &stop) {
			const String *keyString = key->Downcast<String>();

			EOS_Lobby_AttributeData attributeData = {0};
			attributeData.ApiVersion = EOS_LOBBY_ATTRIBUTEDATA_API_LATEST;
			attributeData.Key = keyString->GetUTF8String();

			if(object->IsKindOfClass(String::GetMetaClass()))
			{
				String *valueString = object->Downcast<String>();
				attributeData.ValueType = EOS_EAttributeType::EOS_AT_STRING;
				attributeData.Value.AsUtf8 = valueString->GetUTF8String();
			}
			else if(object->IsKindOfClass(Number::GetMetaClass()))
			{
				Number *valueNumber = object->Downcast<Number>();
				switch(valueNumber->GetType())
				{
					case Number::Type::Boolean:
					{
						attributeData.ValueType = EOS_EAttributeType::EOS_AT_BOOLEAN;
						attributeData.Value.AsBool = valueNumber->GetBoolValue();
						break;
					}

					case Number::Type::Float32:
					case Number::Type::Float64:
					{
						attributeData.ValueType = EOS_EAttributeType::EOS_AT_DOUBLE;
						attributeData.Value.AsDouble = valueNumber->GetDoubleValue();
						break;
					}

					case Number::Type::Int8:
					case Number::Type::Int16:
					case Number::Type::Int32:
					case Number::Type::Int64:
					{
						attributeData.ValueType = EOS_EAttributeType::EOS_AT_INT64;
						attributeData.Value.AsInt64 = valueNumber->GetInt64Value();
						break;
					}

					default:
					{
						RN_ASSERT(false, "Unsupported attribute type! (needs to be intN, float or double)");
					}
				}
			}
			else
			{
				RN_ASSERT(false, "Unsupported attribute type! (needs to be String or Number)");
			}

			EOS_LobbyModification_AddAttributeOptions attributeOptions = {0};
			attributeOptions.ApiVersion = EOS_LOBBYMODIFICATION_ADDATTRIBUTE_API_LATEST;
			attributeOptions.Visibility = EOS_ELobbyAttributeVisibility::EOS_LAT_PUBLIC;
			attributeOptions.Attribute = &attributeData;

			EOS_LobbyModification_AddAttribute(modificationHandle, &attributeOptions);
		});

		EOS_Lobby_UpdateLobbyOptions updateLobbyOptions = {0};
		updateLobbyOptions.ApiVersion = EOS_LOBBY_UPDATELOBBY_API_LATEST;
		updateLobbyOptions.LobbyModificationHandle = modificationHandle;

		EOS_Lobby_UpdateLobby(lobbyInterfaceHandle, &updateLobbyOptions, this, EOSLobbyManager::LobbyOnUpdateCallback);
	}

	void EOSConnectedLobbyInfo::SetLobbyMaxPlayers(size_t playerCount)
	{
		//Can only edit a lobby if connected to it and the owner
		if(_status != Status::Connected || !_isHost) return;

		EOS_Lobby_UpdateLobbyModificationOptions modificationOptions = {0};
		modificationOptions.ApiVersion = EOS_LOBBY_UPDATELOBBYMODIFICATION_API_LATEST;
		modificationOptions.LobbyId = _lobbyID->GetUTF8String();
		modificationOptions.LocalUserId = EOSWorld::GetInstance()->GetUserID();

		EOS_HLobby lobbyInterfaceHandle = EOS_Platform_GetLobbyInterface(EOSWorld::GetInstance()->GetPlatformHandle());
		
		EOS_HLobbyModification modificationHandle;
		if(EOS_Lobby_UpdateLobbyModification(lobbyInterfaceHandle, &modificationOptions, &modificationHandle) != EOS_EResult::EOS_Success)
		{
			RNDebug("Failed creating EOS Lobby modification handle");
			return;
		}

		EOS_LobbyModification_SetMaxMembersOptions maxMembersOptions = {0};
		maxMembersOptions.ApiVersion = EOS_LOBBYMODIFICATION_SETMAXMEMBERS_API_LATEST;
		maxMembersOptions.MaxMembers = static_cast<uint32_t>(playerCount);
		EOS_LobbyModification_SetMaxMembers(modificationHandle, &maxMembersOptions);
		
		EOS_LobbyModification_SetPermissionLevelOptions permissionLevelOptions = {0};
		permissionLevelOptions.ApiVersion = EOS_LOBBYMODIFICATION_SETPERMISSIONLEVEL_API_LATEST;
		permissionLevelOptions.PermissionLevel = playerCount == 1 ? EOS_ELobbyPermissionLevel::EOS_LPL_INVITEONLY : EOS_ELobbyPermissionLevel::EOS_LPL_PUBLICADVERTISED;
		EOS_LobbyModification_SetPermissionLevel(modificationHandle, &permissionLevelOptions);

		EOS_Lobby_UpdateLobbyOptions updateLobbyOptions = {0};
		updateLobbyOptions.ApiVersion = EOS_LOBBY_UPDATELOBBY_API_LATEST;
		updateLobbyOptions.LobbyModificationHandle = modificationHandle;

		EOS_Lobby_UpdateLobby(lobbyInterfaceHandle, &updateLobbyOptions, this, EOSLobbyManager::LobbyOnUpdateCallback);
	}

	EOS_ProductUserId EOSConnectedLobbyInfo::GetLobbyOwnerID() const
	{
		RN_ASSERT(_status == Status::Connected, "Cannot query owner of lobby: not connected to any lobby.");

		EOS_LobbyDetails_GetLobbyOwnerOptions getLobbyOwnerOptions = {0};
		getLobbyOwnerOptions.ApiVersion = EOS_LOBBYDETAILS_GETLOBBYOWNER_API_LATEST;
		return EOS_LobbyDetails_GetLobbyOwner(_lobbyDetails, &getLobbyOwnerOptions);
	}

	bool EOSConnectedLobbyInfo::HasRemoteMember(EOS_ProductUserId productUserID) const
	{
		if(!productUserID || _status != Status::Connected) return false;
		if(productUserID == GetLobbyOwnerID()) return true;
		for(EOS_ProductUserId peer : _remotePeers)
		{
			if(peer == productUserID) return true;
		}
		return false;
	}

	EOSLobbySearchParameter::EOSLobbySearchParameter(String *name, Comparator comparator) :
		_name(SafeRetain(name)), _comparator(comparator)
	{
	}

	EOSLobbySearchParameter::~EOSLobbySearchParameter()
	{
		SafeRelease(_name);
	}

	EOSLobbySearchParameterString::EOSLobbySearchParameterString(String *name, String *content, Comparator comparator) :
		EOSLobbySearchParameter(name, comparator), _content(SafeRetain(content))
	{
	}

	EOSLobbySearchParameterString::~EOSLobbySearchParameterString()
	{
		SafeRelease(_content);
	}

	const String *EOSLobbyInfo::GetDescription() const
	{
		return RNSTR("<" << GetClass()->GetFullname() << ":" << (void *)this << ">\n{\n	lobbyName: " << lobbyName << ",\n	lobbyLevel: " << lobbyLevel << ",\n	lobbyVersion: " << lobbyVersion << ",\n	maximumPlayerCount: " << maximumPlayerCount << ",\n	currentPlayerCount: " << currentPlayerCount << "\n}");
	}

	String *EOSLobbyInfo::GetAttribute(const String *key) const
	{
		if(!lobbyHandle || !key) return nullptr;

		EOS_LobbyDetails_CopyAttributeByKeyOptions options;
		options.ApiVersion = EOS_LOBBYDETAILS_COPYATTRIBUTEBYKEY_API_LATEST;
		options.AttrKey = key->GetUTF8String();

		EOS_Lobby_Attribute *attribute = nullptr;
		if(EOS_LobbyDetails_CopyAttributeByKey(lobbyHandle, &options, &attribute) == EOS_EResult::EOS_Success && attribute)
		{
			String *value = nullptr;
			if(attribute->Data && attribute->Data->ValueType == EOS_EAttributeType::EOS_AT_STRING && attribute->Data->Value.AsUtf8)
			{
				value = new String(attribute->Data->Value.AsUtf8);
				value->Autorelease();
			}

			EOS_Lobby_Attribute_Release(attribute);
			return value;
		}

		return nullptr;
	}

	RecursiveLockable EOSLobbyManager::_audioCallbackLock;
	EOSLobbyManager *EOSLobbyManager::_audioCallbackManager = nullptr;
	uintptr_t EOSLobbyManager::_nextAudioCallbackToken = 1;

	EOSLobbyManager::EOSLobbyManager(EOSWorld *world) :
		_isVoiceEnabled(false), _isVoiceUnmixed(true), _useManualAudioInput(false), _isLocalPlayerMuted(false), _audioReceivedCallback(nullptr), _audioBeforeSendCallback(nullptr)
	{
		_lobbyInterfaceHandle = EOS_Platform_GetLobbyInterface(world->GetPlatformHandle());

		_rtcInterfaceHandle = EOS_Platform_GetRTCInterface(world->GetPlatformHandle());
		_rtcAudioInterfaceHandle = EOS_RTC_GetAudioInterface(_rtcInterfaceHandle);

		EOS_Lobby_AddNotifyLobbyMemberStatusReceivedOptions statusOptions = {};
		statusOptions.ApiVersion = EOS_LOBBY_ADDNOTIFYLOBBYMEMBERSTATUSRECEIVED_API_LATEST;
		_memberStatusReceivedNotificationID = EOS_Lobby_AddNotifyLobbyMemberStatusReceived(_lobbyInterfaceHandle, &statusOptions, this, LobbyOnMemberStatusReceived);

		LockGuard<RecursiveLockable> lock(_audioCallbackLock);
		_audioCallbackManager = this;
	}

	EOSLobbyManager::~EOSLobbyManager()
	{
		RN_ASSERT(Thread::GetCurrentThread() == Thread::GetMainThread(), "Lobby manager destruction must run on the main thread");
		{
			LockGuard<RecursiveLockable> lock(_audioCallbackLock);
			if(_audioCallbackManager == this) _audioCallbackManager = nullptr;
			_audioReceivedCallback = nullptr;
			_audioBeforeSendCallback = nullptr;
		}
		ResetLobbySearchCallback();
		for(auto *connectedLobby : _connectedLobbies)
		{
			RemoveLobbyAudioNotifications(connectedLobby);
			connectedLobby->Release();
		}
		if(_lobbyInterfaceHandle && _memberStatusReceivedNotificationID != EOS_INVALID_NOTIFICATIONID) EOS_Lobby_RemoveNotifyLobbyMemberStatusReceived(_lobbyInterfaceHandle, _memberStatusReceivedNotificationID);
	}

	void EOSLobbyManager::AddLobbyAudioNotification(EOSConnectedLobbyInfo *connectedLobbyInfo, EOS_ProductUserId userID, const char *roomName, bool beforeRender)
	{
		RN_ASSERT(Thread::GetCurrentThread() == Thread::GetMainThread(), "Audio registration must run on the main thread");
		uintptr_t token;
		uintptr_t &lobbyToken = beforeRender ? connectedLobbyInfo->_audioBeforeRenderCallbackToken : connectedLobbyInfo->_audioBeforeSendCallbackToken;
		{
			LockGuard<RecursiveLockable> lock(_audioCallbackLock);
			if(_audioCallbackManager != this || !_isVoiceEnabled || !_nextAudioCallbackToken) return;
			if(connectedLobbyInfo->_status != EOSConnectedLobbyInfo::Status::Connected) return;
			if(beforeRender ? !_audioReceivedCallback : !_audioBeforeSendCallback) return;
			if(lobbyToken) return;
			token = _nextAudioCallbackToken++;
			lobbyToken = token;
			_audioCallbackLobbies.emplace(token, connectedLobbyInfo);
		}

		EOS_NotificationId &notificationID = beforeRender ? connectedLobbyInfo->_audioBeforeRenderNotificationID : connectedLobbyInfo->_audioBeforeSendNotificationID;
		if(beforeRender)
		{
			EOS_RTCAudio_AddNotifyAudioBeforeRenderOptions options = {};
			options.ApiVersion = EOS_RTCAUDIO_ADDNOTIFYAUDIOBEFORERENDER_API_LATEST;
			options.LocalUserId = userID;
			options.bUnmixedAudio = _isVoiceUnmixed;
			options.RoomName = roomName;
			notificationID = EOS_RTCAudio_AddNotifyAudioBeforeRender(_rtcAudioInterfaceHandle, &options, reinterpret_cast<void *>(token), LobbyAudioOnBeforeRenderCallback);
		}
		else
		{
			EOS_RTCAudio_AddNotifyAudioBeforeSendOptions options = {};
			options.ApiVersion = EOS_RTCAUDIO_ADDNOTIFYAUDIOBEFORESEND_API_LATEST;
			options.LocalUserId = userID;
			options.RoomName = roomName;
			notificationID = EOS_RTCAudio_AddNotifyAudioBeforeSend(_rtcAudioInterfaceHandle, &options, reinterpret_cast<void *>(token), LobbyAudioOnBeforeSendCallback);
		}

		if(notificationID == EOS_INVALID_NOTIFICATIONID)
		{
			LockGuard<RecursiveLockable> lock(_audioCallbackLock);
			_audioCallbackLobbies.erase(token);
			lobbyToken = 0;
		}
	}

	void EOSLobbyManager::RemoveLobbyAudioNotifications(EOSConnectedLobbyInfo *connectedLobbyInfo, bool removeBeforeRender, bool removeBeforeSend)
	{
		RN_ASSERT(Thread::GetCurrentThread() == Thread::GetMainThread(), "Audio removal must run on the main thread");
		if(!connectedLobbyInfo) return;
		EOS_NotificationId renderID = EOS_INVALID_NOTIFICATIONID;
		EOS_NotificationId sendID = EOS_INVALID_NOTIFICATIONID;
		{
			LockGuard<RecursiveLockable> lock(_audioCallbackLock);
			if(removeBeforeRender)
			{
				_audioCallbackLobbies.erase(connectedLobbyInfo->_audioBeforeRenderCallbackToken);
				connectedLobbyInfo->_audioBeforeRenderCallbackToken = 0;
				renderID = connectedLobbyInfo->_audioBeforeRenderNotificationID;
				connectedLobbyInfo->_audioBeforeRenderNotificationID = EOS_INVALID_NOTIFICATIONID;
			}
			if(removeBeforeSend)
			{
				_audioCallbackLobbies.erase(connectedLobbyInfo->_audioBeforeSendCallbackToken);
				connectedLobbyInfo->_audioBeforeSendCallbackToken = 0;
				sendID = connectedLobbyInfo->_audioBeforeSendNotificationID;
				connectedLobbyInfo->_audioBeforeSendNotificationID = EOS_INVALID_NOTIFICATIONID;
			}
		}

		if(!_rtcAudioInterfaceHandle) return;
		if(renderID != EOS_INVALID_NOTIFICATIONID) EOS_RTCAudio_RemoveNotifyAudioBeforeRender(_rtcAudioInterfaceHandle, renderID);
		if(sendID != EOS_INVALID_NOTIFICATIONID) EOS_RTCAudio_RemoveNotifyAudioBeforeSend(_rtcAudioInterfaceHandle, sendID);
	}

	size_t EOSLobbyManager::GetConnectedLobbyCount() const
	{
		size_t counter = 0;
		for(auto lobby : _connectedLobbies)
		{
			if(lobby->_status == EOSConnectedLobbyInfo::Status::Connected)
			{
				counter += 1;
			}
		}
		
		return counter;
	}

	size_t EOSLobbyManager::GetConnectingLobbyCount() const
	{
		size_t counter = 0;
		for(auto lobby : _connectedLobbies)
		{
			if(lobby->_status == EOSConnectedLobbyInfo::Status::Connecting || lobby->_status == EOSConnectedLobbyInfo::Status::Creating)
			{
				counter += 1;
			}
		}
		
		return counter;
	}

	void EOSLobbyManager::SetGlobalAudioOptions(bool voiceEnabled, bool unmixed, std::function<void(const RN::String *eosUserID, RN::uint32 sampleRate, RN::uint32 channels, RN::uint32 framesCount, RN::int16 *frames, EOSConnectedLobbyInfo *connectedLobbyInfo)> audioReceivedCallback, std::function<void(RN::uint32 sampleRate, RN::uint32 channels, RN::uint32 framesCount, RN::int16 *frames, EOSConnectedLobbyInfo *connectedLobbyInfo)> audioBeforeSendCallback, bool manualAudioInput)
	{
		RN_ASSERT(Thread::GetCurrentThread() == Thread::GetMainThread(), "Audio options must be set on the main thread");
		// Wait for active callbacks before unregistering. EOS does not document
		// whether RemoveNotify waits for them.
		{
			LockGuard<RecursiveLockable> lock(_audioCallbackLock);
			_audioReceivedCallback = voiceEnabled ? audioReceivedCallback : nullptr;
			_audioBeforeSendCallback = voiceEnabled ? audioBeforeSendCallback : nullptr;
			_isVoiceEnabled = voiceEnabled;
			_isVoiceUnmixed = unmixed;
			_useManualAudioInput = manualAudioInput;
		}

		const bool removeBeforeRender = !voiceEnabled || !audioReceivedCallback;
		const bool removeBeforeSend = !voiceEnabled || !audioBeforeSendCallback;
		if(removeBeforeRender || removeBeforeSend)
		{
			for(auto *connectedLobby : _connectedLobbies)
			{
				RemoveLobbyAudioNotifications(connectedLobby, removeBeforeRender, removeBeforeSend);
			}
		}
	}

	void EOSLobbyManager::SetLocalPlayerMuted(bool mute)
	{
		if(mute == _isLocalPlayerMuted) return;
		
		//Mute in all connected lobbies
		for(auto *lobby : _connectedLobbies)
		{
			if(lobby->_status != EOSConnectedLobbyInfo::Status::Connected || !lobby->_lobbyID)
			{
				continue;
			}
			
			EOS_Lobby_GetRTCRoomNameOptions roomNameOptions = {};
			roomNameOptions.ApiVersion = EOS_LOBBY_GETRTCROOMNAME_API_LATEST;
			roomNameOptions.LobbyId = lobby->_lobbyID->GetUTF8String();
			roomNameOptions.LocalUserId = EOSWorld::GetInstance()->GetUserID();
			char roomNameBuffer[512];
			RN::uint32 roomNameLength = 512;
			EOS_EResult roomNameResult = EOS_Lobby_GetRTCRoomName(_lobbyInterfaceHandle, &roomNameOptions, roomNameBuffer, &roomNameLength);
			if(roomNameResult == EOS_EResult::EOS_Success)
			{
				EOS_RTCAudio_UpdateSendingOptions sendingOptions = {};
				sendingOptions.ApiVersion = EOS_RTCAUDIO_UPDATESENDING_API_LATEST;
				sendingOptions.RoomName = roomNameBuffer;
				sendingOptions.LocalUserId = EOSWorld::GetInstance()->GetUserID();
				sendingOptions.AudioStatus = mute ? EOS_ERTCAudioStatus::EOS_RTCAS_Disabled : EOS_ERTCAudioStatus::EOS_RTCAS_Enabled;
				EOS_RTCAudio_UpdateSending(_rtcAudioInterfaceHandle, &sendingOptions, nullptr, LobbyAudioOnUpdateSendingCallback);
			}
			else
			{
				RNInfo("EOS voice update sending skipped because RTC room name lookup failed result=" << EOS_EResult_ToString(roomNameResult) << " lobbyID=" << lobby->_lobbyID->GetUTF8String());
			}
		}

		_isLocalPlayerMuted = mute;
	}

	EOSConnectedLobbyInfo *EOSLobbyManager::CreateLobby(int64 createLobbyTimestamp, String *lobbyName, String *lobbyLevel, uint8 maxUsers, std::function<void(EOSResult, EOSConnectedLobbyInfo *)> callback, String *lobbyVersion, bool hasPassword, const String *lobbyIDOverride)
	{
		if(EOSWorld::GetInstance()->GetLoginState() != EOSWorld::LoginStateIsLoggedIn)
		{
			if(callback) callback(EOSResult::NotLoggedIn, nullptr);
			return nullptr;
		}

		if(!EOSWorld::GetInstance()->GetHasNetworkConnection())
		{
			if(callback) callback(EOSResult::NoConnection, nullptr);
			return nullptr;
		}

		RN_ASSERT(!lobbyIDOverride || (lobbyIDOverride->GetLength() <= EOS_LOBBY_MAX_LOBBYIDOVERRIDE_LENGTH && lobbyIDOverride->GetLength() >= EOS_LOBBY_MIN_LOBBYIDOVERRIDE_LENGTH), "Lobby ID override has an unsupported number of characters");

		RNInfo("CreateLobby name = " << lobbyName << ", level = " << lobbyLevel << ", maxUsers = " << maxUsers);

		EOSConnectedLobbyInfo *connectedLobbyInfo = new EOSConnectedLobbyInfo();
		connectedLobbyInfo->_status = EOSConnectedLobbyInfo::Status::Creating;
		connectedLobbyInfo->_didJoinLobbyCallback = callback;
		connectedLobbyInfo->_lobbyName = SafeRetain(lobbyName);
		connectedLobbyInfo->_lobbyLevel = SafeRetain(lobbyLevel);
		connectedLobbyInfo->_lobbyVersion = SafeRetain(lobbyVersion);
		connectedLobbyInfo->_createTimestamp = createLobbyTimestamp;
		connectedLobbyInfo->_lobbyHasPassword = hasPassword;
		_connectedLobbies.push_back(connectedLobbyInfo);

		EOS_Lobby_CreateLobbyOptions options = {};
		options.ApiVersion = EOS_LOBBY_CREATELOBBY_API_LATEST;
		options.LocalUserId = EOSWorld::GetInstance()->GetUserID();
		connectedLobbyInfo->_creatorUserID = options.LocalUserId;
		options.MaxLobbyMembers = maxUsers;
		//Don't include lobbies with max 1 users in any search results, nobody can join them anyway
		options.PermissionLevel = maxUsers == 1 ? EOS_ELobbyPermissionLevel::EOS_LPL_INVITEONLY : EOS_ELobbyPermissionLevel::EOS_LPL_PUBLICADVERTISED;
		options.bPresenceEnabled = false;
		options.bDisableHostMigration = false; //Allow host migration
		options.bEnableJoinById = true;
		options.BucketId = "Server"; //Top-level filtering criteria, called the Bucket ID, which is specific to your game; often formatted like "GameMode:Region:MapName"
		if(lobbyIDOverride) options.LobbyId = lobbyIDOverride->GetUTF8String();

		EOS_Lobby_LocalRTCOptions localRTCOptions = {0};
		if(_isVoiceEnabled)
		{
			options.bEnableRTCRoom = true;

			localRTCOptions.ApiVersion = EOS_LOBBY_LOCALRTCOPTIONS_API_LATEST;
			localRTCOptions.bLocalAudioDeviceInputStartsMuted = _isLocalPlayerMuted;
			localRTCOptions.bUseManualAudioInput = _useManualAudioInput;
			localRTCOptions.bUseManualAudioOutput = false;

			if(_audioReceivedCallback)
			{
				localRTCOptions.bUseManualAudioOutput = true;
			}
			RNInfo("EOS voice create lobby RTC enabled startsMuted=" << localRTCOptions.bLocalAudioDeviceInputStartsMuted << " manualInput=" << localRTCOptions.bUseManualAudioInput << " manualOutput=" << localRTCOptions.bUseManualAudioOutput << " hasAudioReceivedCallback=" << static_cast<bool>(_audioReceivedCallback) << " hasAudioBeforeSendCallback=" << static_cast<bool>(_audioBeforeSendCallback));
			options.LocalRTCOptions = &localRTCOptions;
		}

		EOS_Lobby_CreateLobby(_lobbyInterfaceHandle, &options, connectedLobbyInfo, LobbyOnCreateCallback);
		
		return connectedLobbyInfo;
	}

	EOSConnectedLobbyInfo *EOSLobbyManager::JoinLobby(EOSLobbyInfo *lobbyInfo, std::function<void(EOSResult, EOSConnectedLobbyInfo *)> callback)
	{
		if(EOSWorld::GetInstance()->GetLoginState() != EOSWorld::LoginStateIsLoggedIn)
		{
			if(callback) callback(EOSResult::NotLoggedIn, nullptr);
			return nullptr;
		}

		if(!EOSWorld::GetInstance()->GetHasNetworkConnection())
		{
			if(callback) callback(EOSResult::NoConnection, nullptr);
			return nullptr;
		}

		RNInfo("JoinLobby " << lobbyInfo->GetDescription());

		EOSConnectedLobbyInfo *connectedLobbyInfo = new EOSConnectedLobbyInfo();
		connectedLobbyInfo->_status = EOSConnectedLobbyInfo::Status::Connecting;
		connectedLobbyInfo->_didJoinLobbyCallback = callback;
		_connectedLobbies.push_back(connectedLobbyInfo);

		EOS_Lobby_JoinLobbyOptions joinOptions = {0};
		joinOptions.ApiVersion = EOS_LOBBY_JOINLOBBY_API_LATEST;
		joinOptions.LocalUserId = EOSWorld::GetInstance()->GetUserID();
		joinOptions.LobbyDetailsHandle = lobbyInfo->lobbyHandle;
		joinOptions.bPresenceEnabled = false;

		EOS_Lobby_LocalRTCOptions localRTCOptions = {0};
		localRTCOptions.ApiVersion = EOS_LOBBY_LOCALRTCOPTIONS_API_LATEST;
		joinOptions.LocalRTCOptions = &localRTCOptions;
		if(_isVoiceEnabled)
		{
			localRTCOptions.bLocalAudioDeviceInputStartsMuted = _isLocalPlayerMuted;
			localRTCOptions.bUseManualAudioInput = _useManualAudioInput;
			localRTCOptions.bUseManualAudioOutput = false;

			if(_audioReceivedCallback)
			{
				localRTCOptions.bUseManualAudioOutput = true;
			}
			RNInfo("EOS voice join lobby RTC enabled startsMuted=" << localRTCOptions.bLocalAudioDeviceInputStartsMuted << " manualInput=" << localRTCOptions.bUseManualAudioInput << " manualOutput=" << localRTCOptions.bUseManualAudioOutput << " hasAudioReceivedCallback=" << static_cast<bool>(_audioReceivedCallback) << " hasAudioBeforeSendCallback=" << static_cast<bool>(_audioBeforeSendCallback));
		}
		else
		{
			// Existing lobbies may have RTC enabled. Suppress automatic SDK audio.
			localRTCOptions.bLocalAudioDeviceInputStartsMuted = true;
			localRTCOptions.bUseManualAudioInput = true;
			localRTCOptions.bUseManualAudioOutput = true;
		}

		EOS_Lobby_JoinLobby(_lobbyInterfaceHandle, &joinOptions, connectedLobbyInfo, LobbyOnJoinCallback);
		
		return connectedLobbyInfo;
	}

	void EOSLobbyManager::SearchLobby(bool includePrivate, bool includePublic, uint32 maxResults, std::function<void(EOSResult, RN::Array *)> callback, const RN::String *lobbyID, RN::Array *searchFilter, const RN::String *eosUserID)
	{
		if(EOSWorld::GetInstance()->GetLoginState() != EOSWorld::LoginStateIsLoggedIn)
		{
			if(callback) callback(EOSResult::NotLoggedIn, nullptr);
			return;
		}

		if(!EOSWorld::GetInstance()->GetHasNetworkConnection())
		{
			if(callback) callback(EOSResult::NoConnection, nullptr);
			return;
		}

		EOSLobbySearch *searchData = new EOSLobbySearch();
		searchData->callback = callback;

		EOS_Lobby_CreateLobbySearchOptions searchOptions = {0};
		searchOptions.ApiVersion = EOS_LOBBY_CREATELOBBYSEARCH_API_LATEST;
		searchOptions.MaxResults = std::min(maxResults, static_cast<uint32>(EOS_LOBBY_MAX_SEARCH_RESULTS));

		if(EOS_Lobby_CreateLobbySearch(_lobbyInterfaceHandle, &searchOptions, &searchData->handle) != EOS_EResult::EOS_Success)
		{
			RNDebug("Failed creating EOS Lobby search handle");
			if(callback) callback(EOSResult::Other, nullptr);
			return;
		}

		if(eosUserID)
		{
			RNInfo("SearchLobby by eosUserID " << eosUserID);

			EOS_LobbySearch_SetTargetUserIdOptions targetUserIDOptions = {0};
			targetUserIDOptions.ApiVersion = EOS_LOBBYSEARCH_SETTARGETUSERID_API_LATEST;
			targetUserIDOptions.TargetUserId = EOSWorld::GetInstance()->GetUserIDFromString(eosUserID);
			EOS_LobbySearch_SetTargetUserId(searchData->handle, &targetUserIDOptions);
		}
		else if(lobbyID)
		{
			RNInfo("SearchLobby by lobbyID " << lobbyID);

			EOS_LobbySearch_SetLobbyIdOptions lobbyIDOptions = {0};
			lobbyIDOptions.ApiVersion = EOS_LOBBYSEARCH_SETLOBBYID_API_LATEST;
			lobbyIDOptions.LobbyId = lobbyID->GetUTF8String();
			EOS_LobbySearch_SetLobbyId(searchData->handle, &lobbyIDOptions);
		}
		else //Can't set anything else if setting a lobby id!
		{
			RNInfo("SearchLobby by filters " << (searchFilter ? searchFilter->GetCount() : 0));

			EOS_Lobby_AttributeData timestampAttributeData = {0};
			timestampAttributeData.ApiVersion = EOS_LOBBY_ATTRIBUTEDATA_API_LATEST;
			timestampAttributeData.ValueType = EOS_EAttributeType::EOS_AT_INT64;
			timestampAttributeData.Key = "timestamp";
			timestampAttributeData.Value.AsInt64 = std::numeric_limits<int64>::max();

			EOS_LobbySearch_SetParameterOptions timestampSearchParameterOptions = {0};
			timestampSearchParameterOptions.ApiVersion = EOS_LOBBYSEARCH_SETPARAMETER_API_LATEST;
			timestampSearchParameterOptions.ComparisonOp = EOS_EComparisonOp::EOS_CO_LESSTHANOREQUAL;
			timestampSearchParameterOptions.Parameter = &timestampAttributeData;

			EOS_LobbySearch_SetParameter(searchData->handle, &timestampSearchParameterOptions);

			if(includePublic != includePrivate)
			{
				EOS_Lobby_AttributeData attributeData = {0};
				attributeData.ApiVersion = EOS_LOBBY_ATTRIBUTEDATA_API_LATEST;
				attributeData.ValueType = EOS_EAttributeType::EOS_AT_BOOLEAN;
				attributeData.Key = "hasPassword";
				attributeData.Value.AsBool = includePrivate;

				EOS_LobbySearch_SetParameterOptions searchParameterOptions = {0};
				searchParameterOptions.ApiVersion = EOS_LOBBYSEARCH_SETPARAMETER_API_LATEST;
				searchParameterOptions.ComparisonOp = EOS_EComparisonOp::EOS_CO_EQUAL;
				searchParameterOptions.Parameter = &attributeData;

				EOS_LobbySearch_SetParameter(searchData->handle, &searchParameterOptions);
			}

			if(searchFilter && searchFilter->GetCount() > 0)
			{
				searchFilter->Enumerate<EOSLobbySearchParameter>([&](EOSLobbySearchParameter *param, size_t index, bool &stop) {
					EOSLobbySearchParameterString *paramString = param->Downcast<EOSLobbySearchParameterString>();
					if(paramString)
					{
						RNInfo("SearchLobby filter " << index << ": " << paramString->_name << " = " << paramString->_content << ", op = " << static_cast<int>(paramString->_comparator));

						EOS_Lobby_AttributeData attributeData = {0};
						attributeData.ApiVersion = EOS_LOBBY_ATTRIBUTEDATA_API_LATEST;
						attributeData.ValueType = EOS_EAttributeType::EOS_AT_STRING;
						attributeData.Key = paramString->_name->GetUTF8String();
						attributeData.Value.AsUtf8 = paramString->_content->GetUTF8String();

						EOS_LobbySearch_SetParameterOptions searchParameterOptions = {0};
						searchParameterOptions.ApiVersion = EOS_LOBBYSEARCH_SETPARAMETER_API_LATEST;
						searchParameterOptions.Parameter = &attributeData;

						if(paramString->_comparator == EOSLobbySearchParameter::ComparatorEqual)
						{
							searchParameterOptions.ComparisonOp = EOS_EComparisonOp::EOS_CO_EQUAL;
						}
						else if(paramString->_comparator == EOSLobbySearchParameter::ComparatorNotEqual)
						{
							searchParameterOptions.ComparisonOp = EOS_EComparisonOp::EOS_CO_NOTEQUAL;
						}
						else if(paramString->_comparator == EOSLobbySearchParameter::ComparatorStringAnyOf)
						{
							searchParameterOptions.ComparisonOp = EOS_EComparisonOp::EOS_CO_ANYOF;
						}
						else if(paramString->_comparator == EOSLobbySearchParameter::ComparatorStringNotAnyOf)
						{
							searchParameterOptions.ComparisonOp = EOS_EComparisonOp::EOS_CO_NOTANYOF;
						}
						else
						{
							RN_ASSERT(false, "Unsupported comparator!");
						}

						EOS_LobbySearch_SetParameter(searchData->handle, &searchParameterOptions);
					}
				});
			}
		}

		EOS_LobbySearch_FindOptions findOptions = {0};
		findOptions.ApiVersion = EOS_LOBBYSEARCH_FIND_API_LATEST;
		findOptions.LocalUserId = EOSWorld::GetInstance()->GetUserID();

		//Clear up previous lobby searches
		for(int i = _lobbySearches.size() - 1; i >= 0; i--)
		{
			if(!_lobbySearches[i]->handle)
			{
				delete _lobbySearches[i];
				_lobbySearches.erase(_lobbySearches.begin() + i);
			}
		}
		_lobbySearches.push_back(searchData);

		RNInfo("Start searching lobbies");
		EOS_LobbySearch_Find(searchData->handle, &findOptions, searchData, LobbyOnSearchCallback);
	}

	void EOSLobbyManager::ResetLobbySearchCallback()
	{
		for(auto search : _lobbySearches)
		{
			if(search->handle) EOS_LobbySearch_Release(search->handle);
			delete search;
		}
		_lobbySearches.clear();
	}

	inline EOSResult GetLobbyCreationFailure(EOS_EResult result)
	{
		if(result == EOS_EResult::EOS_NoConnection || result == EOS_EResult::EOS_TimedOut) return EOSResult::NoConnection;
		if(result == EOS_EResult::EOS_InvalidAuth) return EOSResult::NotLoggedIn;
		return EOSResult::Other;
	}

	void EOSLobbyManager::LobbyOnCreateCallback(const EOS_Lobby_CreateLobbyCallbackInfo *Data)
	{
		if(!EOS_EResult_IsOperationComplete(Data->ResultCode)) return;

		EOSConnectedLobbyInfo *connectedLobbyInfo = static_cast<EOSConnectedLobbyInfo *>(Data->ClientData);
		EOSWorld *world = EOSWorld::GetInstance();
		if(!world) return;
		EOSLobbyManager *lobbyManager = world->GetLobbyManager();
		if(!lobbyManager) return;

		RNInfo("LobbyOnCreateCallback result " << EOS_EResult_ToString(Data->ResultCode));

		if(Data->ResultCode == EOS_EResult::EOS_Success)
		{
			RNDebug("Lobby successfully created with ID: " << Data->LobbyId);

			connectedLobbyInfo->_lobbyID = new String(Data->LobbyId);
			connectedLobbyInfo->_isHost = true;

			EOS_Lobby_UpdateLobbyModificationOptions modificationOptions = {0};
			modificationOptions.ApiVersion = EOS_LOBBY_UPDATELOBBYMODIFICATION_API_LATEST;
			modificationOptions.LobbyId = Data->LobbyId;
			modificationOptions.LocalUserId = connectedLobbyInfo->_creatorUserID;

			EOS_HLobbyModification modificationHandle;
			EOS_EResult result = EOS_Lobby_UpdateLobbyModification(lobbyManager->_lobbyInterfaceHandle, &modificationOptions, &modificationHandle);
			if(result != EOS_EResult::EOS_Success)
			{
				lobbyManager->AbortLobbyPublication(connectedLobbyInfo, result);
				return;
			}

			EOS_Lobby_AttributeData searchableAttributeData = {0};
			searchableAttributeData.ApiVersion = EOS_LOBBY_ATTRIBUTEDATA_API_LATEST;
			searchableAttributeData.ValueType = EOS_EAttributeType::EOS_AT_BOOLEAN;
			searchableAttributeData.Key = "hasPassword";
			searchableAttributeData.Value.AsBool = connectedLobbyInfo->_lobbyHasPassword;

			EOS_LobbyModification_AddAttributeOptions attributeOptions = {0};
			attributeOptions.ApiVersion = EOS_LOBBYMODIFICATION_ADDATTRIBUTE_API_LATEST;
			attributeOptions.Visibility = EOS_ELobbyAttributeVisibility::EOS_LAT_PUBLIC;
			auto addAttribute = [&](const EOS_Lobby_AttributeData &attribute) {
				if(result != EOS_EResult::EOS_Success) return;

				attributeOptions.Attribute = &attribute;
				result = EOS_LobbyModification_AddAttribute(modificationHandle, &attributeOptions);
				if(result != EOS_EResult::EOS_Success)
				{
					RNInfo("Failed adding initial EOS lobby attribute " << attribute.Key << ": " << EOS_EResult_ToString(result));
				}
			};

			addAttribute(searchableAttributeData);

			EOS_Lobby_AttributeData timestampAttributeData = {0};
			timestampAttributeData.ApiVersion = EOS_LOBBY_ATTRIBUTEDATA_API_LATEST;
			timestampAttributeData.ValueType = EOS_EAttributeType::EOS_AT_INT64;
			timestampAttributeData.Key = "timestamp";
			timestampAttributeData.Value.AsInt64 = connectedLobbyInfo->_createTimestamp;
			addAttribute(timestampAttributeData);

			if(connectedLobbyInfo->_lobbyName)
			{
				EOS_Lobby_AttributeData attributeData = {0};
				attributeData.ApiVersion = EOS_LOBBY_ATTRIBUTEDATA_API_LATEST;
				attributeData.ValueType = EOS_EAttributeType::EOS_AT_STRING;
				attributeData.Key = "lobbyName";
				attributeData.Value.AsUtf8 = connectedLobbyInfo->_lobbyName->GetUTF8String();
				addAttribute(attributeData);

				//Can be used to filter with to then search by name locally in the returned results
				String *lobbyNameStub = connectedLobbyInfo->_lobbyName->GetSubstring(Range(0, std::min(static_cast<size_t>(3), connectedLobbyInfo->_lobbyName->GetLength())));
				lobbyNameStub->MakeLowercase();

				EOS_Lobby_AttributeData stubAttributeData = {0};
				stubAttributeData.ApiVersion = EOS_LOBBY_ATTRIBUTEDATA_API_LATEST;
				stubAttributeData.ValueType = EOS_EAttributeType::EOS_AT_STRING;
				stubAttributeData.Key = "lobbyNameSearchStub";
				stubAttributeData.Value.AsUtf8 = lobbyNameStub->GetUTF8String();
				addAttribute(stubAttributeData);

				SafeRelease(connectedLobbyInfo->_lobbyName);
			}

			if(connectedLobbyInfo->_lobbyLevel)
			{
				EOS_Lobby_AttributeData attributeData = {0};
				attributeData.ApiVersion = EOS_LOBBY_ATTRIBUTEDATA_API_LATEST;
				attributeData.ValueType = EOS_EAttributeType::EOS_AT_STRING;
				attributeData.Key = "lobbyLevel";
				attributeData.Value.AsUtf8 = connectedLobbyInfo->_lobbyLevel->GetUTF8String();
				addAttribute(attributeData);
				SafeRelease(connectedLobbyInfo->_lobbyLevel);
			}

			if(connectedLobbyInfo->_lobbyVersion)
			{
				EOS_Lobby_AttributeData attributeData = {0};
				attributeData.ApiVersion = EOS_LOBBY_ATTRIBUTEDATA_API_LATEST;
				attributeData.ValueType = EOS_EAttributeType::EOS_AT_STRING;
				attributeData.Key = "lobbyVersion";
				attributeData.Value.AsUtf8 = connectedLobbyInfo->_lobbyVersion->GetUTF8String();
				addAttribute(attributeData);
				SafeRelease(connectedLobbyInfo->_lobbyVersion);
			}

			if(result == EOS_EResult::EOS_Success)
			{
				EOS_Lobby_UpdateLobbyOptions updateLobbyOptions = {0};
				updateLobbyOptions.ApiVersion = EOS_LOBBY_UPDATELOBBY_API_LATEST;
				updateLobbyOptions.LobbyModificationHandle = modificationHandle;
				EOS_Lobby_UpdateLobby(lobbyManager->_lobbyInterfaceHandle, &updateLobbyOptions, connectedLobbyInfo, LobbyOnPublishCallback);
			}
			EOS_LobbyModification_Release(modificationHandle);

			if(result != EOS_EResult::EOS_Success) lobbyManager->AbortLobbyPublication(connectedLobbyInfo, result);
		}
		else
		{
			RNInfo("Failed creating lobby: " << EOS_EResult_ToString(Data->ResultCode) << " voiceEnabled=" << lobbyManager->_isVoiceEnabled << " hasAudioReceivedCallback=" << static_cast<bool>(lobbyManager->_audioReceivedCallback) << " hasAudioBeforeSendCallback=" << static_cast<bool>(lobbyManager->_audioBeforeSendCallback));
			lobbyManager->FailLobbyCreation(connectedLobbyInfo, GetLobbyCreationFailure(Data->ResultCode));
		}
	}

	void EOSLobbyManager::LobbyOnPublishCallback(const EOS_Lobby_UpdateLobbyCallbackInfo *Data)
	{
		if(!EOS_EResult_IsOperationComplete(Data->ResultCode)) return;

		EOSWorld *world = EOSWorld::GetInstance();
		if(!world) return;
		EOSLobbyManager *lobbyManager = world->GetLobbyManager();
		if(!lobbyManager) return;

		EOSConnectedLobbyInfo *connectedLobbyInfo = static_cast<EOSConnectedLobbyInfo *>(Data->ClientData);
		if(Data->ResultCode != EOS_EResult::EOS_Success)
		{
			lobbyManager->AbortLobbyPublication(connectedLobbyInfo, Data->ResultCode);
			return;
		}

		connectedLobbyInfo->_status = EOSConnectedLobbyInfo::Status::Connected;
		const char *lobbyID = connectedLobbyInfo->_lobbyID->GetUTF8String();
		RNInfo("Published initial EOS lobby attributes for " << lobbyID);

		EOS_Lobby_CopyLobbyDetailsHandleOptions copyOptions;
		copyOptions.ApiVersion = EOS_LOBBY_COPYLOBBYDETAILSHANDLE_API_LATEST;
		copyOptions.LocalUserId = connectedLobbyInfo->_creatorUserID;
		copyOptions.LobbyId = lobbyID;
		EOS_Lobby_CopyLobbyDetailsHandle(lobbyManager->_lobbyInterfaceHandle, &copyOptions, &connectedLobbyInfo->_lobbyDetails);

		if(lobbyManager->_isVoiceEnabled && (lobbyManager->_audioReceivedCallback || lobbyManager->_audioBeforeSendCallback))
		{
			EOS_Lobby_GetRTCRoomNameOptions roomNameOptions = {};
			roomNameOptions.ApiVersion = EOS_LOBBY_GETRTCROOMNAME_API_LATEST;
			roomNameOptions.LobbyId = lobbyID;
			roomNameOptions.LocalUserId = connectedLobbyInfo->_creatorUserID;
			char roomNameBuffer[512];
			RN::uint32 roomNameLength = 512;
			EOS_EResult roomNameResult = EOS_Lobby_GetRTCRoomName(lobbyManager->_lobbyInterfaceHandle, &roomNameOptions, roomNameBuffer, &roomNameLength);
			if(roomNameResult == EOS_EResult::EOS_Success)
			{
				lobbyManager->AddLobbyAudioNotification(connectedLobbyInfo, connectedLobbyInfo->_creatorUserID, roomNameBuffer, true);
				lobbyManager->AddLobbyAudioNotification(connectedLobbyInfo, connectedLobbyInfo->_creatorUserID, roomNameBuffer, false);
				RNInfo("EOS voice audio notifications after create lobbyID=" << lobbyID << " renderId=" << connectedLobbyInfo->_audioBeforeRenderNotificationID << " sendId=" << connectedLobbyInfo->_audioBeforeSendNotificationID);
			}
			else
			{
				RNInfo("EOS voice get RTC room name after create failed result=" << EOS_EResult_ToString(roomNameResult) << " lobbyID=" << lobbyID);
			}
		}
		else
		{
			RNInfo("EOS voice skipped audio callback notification registration after create voiceEnabled=" << lobbyManager->_isVoiceEnabled << " hasAudioReceivedCallback=" << static_cast<bool>(lobbyManager->_audioReceivedCallback) << " hasAudioBeforeSendCallback=" << static_cast<bool>(lobbyManager->_audioBeforeSendCallback));
		}

		if(lobbyManager->_isVoiceEnabled && !lobbyManager->_useManualAudioInput)
		{
			EOS_RTCAudio_SetInputDeviceSettingsOptions audioInputSettings = {};
			audioInputSettings.ApiVersion = EOS_RTCAUDIO_SETINPUTDEVICESETTINGS_API_LATEST;
			audioInputSettings.LocalUserId = connectedLobbyInfo->_creatorUserID;
			audioInputSettings.bPlatformAEC = EOS_TRUE;
			EOS_RTCAudio_SetInputDeviceSettings(lobbyManager->_rtcAudioInterfaceHandle, &audioInputSettings, nullptr, LobbyAudioOnSetInputDeviceSettingsCallback);
		}

		auto callback = std::exchange(connectedLobbyInfo->_didJoinLobbyCallback, nullptr);
		if(callback) callback(EOSResult::Success, connectedLobbyInfo);
	}

	void EOSLobbyManager::AbortLobbyPublication(EOSConnectedLobbyInfo *connectedLobbyInfo, EOS_EResult result)
	{
		RNInfo("Failed publishing initial EOS lobby attributes: " << EOS_EResult_ToString(result));

		connectedLobbyInfo->_lobbyCreationError = GetLobbyCreationFailure(result);

		// Destroy the incomplete lobby before reporting failure to callers that may search for it by ID.
		EOS_Lobby_DestroyLobbyOptions options = {};
		options.ApiVersion = EOS_LOBBY_DESTROYLOBBY_API_LATEST;
		options.LocalUserId = connectedLobbyInfo->_creatorUserID;
		options.LobbyId = connectedLobbyInfo->_lobbyID->GetUTF8String();
		EOS_Lobby_DestroyLobby(_lobbyInterfaceHandle, &options, connectedLobbyInfo, LobbyOnAbortPublicationCallback);
	}

	void EOSLobbyManager::LobbyOnAbortPublicationCallback(const EOS_Lobby_DestroyLobbyCallbackInfo *Data)
	{
		if(!EOS_EResult_IsOperationComplete(Data->ResultCode)) return;

		EOSWorld *world = EOSWorld::GetInstance();
		if(!world) return;
		EOSLobbyManager *lobbyManager = world->GetLobbyManager();
		if(!lobbyManager) return;

		RNInfo("EOS lobby publication rollback result " << EOS_EResult_ToString(Data->ResultCode));

		EOSConnectedLobbyInfo *connectedLobbyInfo = static_cast<EOSConnectedLobbyInfo *>(Data->ClientData);
		connectedLobbyInfo->_status = EOSConnectedLobbyInfo::Status::Disconnected;
		SafeRelease(connectedLobbyInfo->_lobbyID);
		lobbyManager->FailLobbyCreation(connectedLobbyInfo, connectedLobbyInfo->_lobbyCreationError);
	}

	void EOSLobbyManager::FailLobbyCreation(EOSConnectedLobbyInfo *connectedLobbyInfo, EOSResult result)
	{
		auto callback = std::exchange(connectedLobbyInfo->_didJoinLobbyCallback, nullptr);
		if(callback) callback(result, connectedLobbyInfo);

		auto position = std::find(_connectedLobbies.begin(), _connectedLobbies.end(), connectedLobbyInfo);
		if(position != _connectedLobbies.end()) _connectedLobbies.erase(position);
		SafeRelease(connectedLobbyInfo);
	}

	void EOSLobbyManager::LobbyOnSearchCallback(const EOS_LobbySearch_FindCallbackInfo *Data)
	{
		EOSLobbySearch *searchData = static_cast<EOSLobbySearch *>(Data->ClientData);

		RNInfo("Lobby search result " << EOS_EResult_ToString(Data->ResultCode));
		if(!EOS_EResult_IsOperationComplete(Data->ResultCode)) return;

		if(Data->ResultCode == EOS_EResult::EOS_Success || Data->ResultCode == EOS_EResult::EOS_NotFound)
		{
			RNDebug("Lobby search successful");

			EOS_LobbySearch_GetSearchResultCountOptions searchResultCountOptions = {0};
			searchResultCountOptions.ApiVersion = EOS_LOBBYSEARCH_GETSEARCHRESULTCOUNT_API_LATEST;

			uint32 resultCount = Data->ResultCode == EOS_EResult::EOS_Success ? EOS_LobbySearch_GetSearchResultCount(searchData->handle, &searchResultCountOptions) : 0;
			RNInfo("Found " << resultCount << " lobbies");

			Array *lobbyInfoArray = new Array();
			for(int i = 0; i < resultCount; i++)
			{
				EOS_LobbySearch_CopySearchResultByIndexOptions copyOptions = {0};
				copyOptions.ApiVersion = EOS_LOBBYSEARCH_COPYSEARCHRESULTBYINDEX_API_LATEST;
				copyOptions.LobbyIndex = i;

				EOS_HLobbyDetails lobbyDetailsHandle = nullptr;
				if(EOS_LobbySearch_CopySearchResultByIndex(searchData->handle, &copyOptions, &lobbyDetailsHandle) != EOS_EResult::EOS_Success)
				{
					RNDebug("Failed fetching search result for lobby at index " << i);
					continue;
				}

				EOSLobbyInfo *lobbyInfo = new EOSLobbyInfo();
				lobbyInfoArray->AddObject(lobbyInfo->Autorelease());

				lobbyInfo->lobbyHandle = lobbyDetailsHandle;

				EOS_LobbyDetails_CopyAttributeByKeyOptions copyAttributesOptions = {0};
				copyAttributesOptions.ApiVersion = EOS_LOBBYDETAILS_COPYATTRIBUTEBYKEY_API_LATEST;
				copyAttributesOptions.AttrKey = "lobbyName";
				EOS_Lobby_Attribute *lobbyNameAttribute = nullptr;
				EOS_LobbyDetails_CopyAttributeByKey(lobbyDetailsHandle, &copyAttributesOptions, &lobbyNameAttribute);
				if(lobbyNameAttribute)
				{
					lobbyInfo->lobbyName = new String(lobbyNameAttribute->Data->Value.AsUtf8);
					EOS_Lobby_Attribute_Release(lobbyNameAttribute);
				}

				copyAttributesOptions.AttrKey = "lobbyLevel";
				EOS_Lobby_Attribute *lobbyLevelAttribute = nullptr;
				EOS_LobbyDetails_CopyAttributeByKey(lobbyDetailsHandle, &copyAttributesOptions, &lobbyLevelAttribute);
				if(lobbyLevelAttribute)
				{
					lobbyInfo->lobbyLevel = new String(lobbyLevelAttribute->Data->Value.AsUtf8);
					EOS_Lobby_Attribute_Release(lobbyLevelAttribute);
				}

				copyAttributesOptions.AttrKey = "lobbyVersion";
				EOS_Lobby_Attribute *lobbyVersionAttribute = nullptr;
				EOS_LobbyDetails_CopyAttributeByKey(lobbyDetailsHandle, &copyAttributesOptions, &lobbyVersionAttribute);
				if(lobbyVersionAttribute)
				{
					lobbyInfo->lobbyVersion = new String(lobbyVersionAttribute->Data->Value.AsUtf8);
					EOS_Lobby_Attribute_Release(lobbyVersionAttribute);
				}

				copyAttributesOptions.AttrKey = "timestamp";
				EOS_Lobby_Attribute *timestampAttribute = nullptr;
				EOS_LobbyDetails_CopyAttributeByKey(lobbyDetailsHandle, &copyAttributesOptions, &timestampAttribute);
				if(timestampAttribute)
				{
					lobbyInfo->createTimestamp = timestampAttribute->Data->Value.AsInt64;
					EOS_Lobby_Attribute_Release(timestampAttribute);
				}

				copyAttributesOptions.AttrKey = "hasPassword";
				EOS_Lobby_Attribute *hasPasswordAttribute = nullptr;
				EOS_LobbyDetails_CopyAttributeByKey(lobbyDetailsHandle, &copyAttributesOptions, &hasPasswordAttribute);
				if(hasPasswordAttribute)
				{
					lobbyInfo->hasPassword = hasPasswordAttribute->Data->Value.AsBool;
					EOS_Lobby_Attribute_Release(hasPasswordAttribute);
				}


				EOS_LobbyDetails_CopyInfoOptions copyInfoOptions = {0};
				copyInfoOptions.ApiVersion = EOS_LOBBYDETAILS_COPYINFO_API_LATEST;
				EOS_LobbyDetails_Info *lobbyDetailsInfo = nullptr;
				EOS_LobbyDetails_CopyInfo(lobbyDetailsHandle, &copyInfoOptions, &lobbyDetailsInfo);

				if(lobbyDetailsInfo)
				{
					lobbyInfo->lobbyID = lobbyDetailsInfo->LobbyId ? new String(lobbyDetailsInfo->LobbyId) : nullptr;
					lobbyInfo->maximumPlayerCount = lobbyDetailsInfo->MaxMembers;
					lobbyInfo->currentPlayerCount = lobbyInfo->maximumPlayerCount - lobbyDetailsInfo->AvailableSlots;
					lobbyInfo->ownerHandle = lobbyDetailsInfo->LobbyOwnerUserId;
					EOS_LobbyDetails_Info_Release(lobbyDetailsInfo);
				}

				RNInfo("Found lobby " << i << ": " << lobbyInfo->GetDescription());
			}

			if(searchData->callback)
			{
				searchData->callback(EOSResult::Success, lobbyInfoArray);
				searchData->callback = nullptr;
			}

			lobbyInfoArray->Release();
		}
		else
		{
			RNDebug("Failed searching lobbies");
			if(searchData->callback)
			{
				if(Data->ResultCode == EOS_EResult::EOS_NoConnection || Data->ResultCode == EOS_EResult::EOS_TimedOut)
				{
					searchData->callback(EOSResult::NoConnection, nullptr);
				}
				else if(Data->ResultCode == EOS_EResult::EOS_InvalidAuth)
				{
					searchData->callback(EOSResult::NotLoggedIn, nullptr);
				}
				else
				{
					searchData->callback(EOSResult::Other, nullptr);
				}

				searchData->callback = nullptr;
			}
		}

		EOS_LobbySearch_Release(searchData->handle);
		searchData->handle = nullptr;
	}

	void EOSLobbyManager::LobbyOnUpdateCallback(const EOS_Lobby_UpdateLobbyCallbackInfo *Data)
	{
		RNInfo("LobbyOnUpdateCallback result " << EOS_EResult_ToString(Data->ResultCode) << ", lobbyID = " << Data->LobbyId);

		if(Data->ResultCode == EOS_EResult::EOS_Success)
		{
			RNDebug("Lobby parameters updated successfully");
		}
		else
		{
			RNDebug("Lobby parameter update failed");
		}
	}

	void EOSLobbyManager::LobbyOnJoinCallback(const EOS_Lobby_JoinLobbyCallbackInfo *Data)
	{
		EOSConnectedLobbyInfo *connectedLobbyInfo = static_cast<EOSConnectedLobbyInfo *>(Data->ClientData);
		EOSWorld *world = EOSWorld::GetInstance();
		if(!world) return;
		EOSLobbyManager *lobbyManager = world->GetLobbyManager();
		if(!lobbyManager) return;

		RNInfo("LobbyOnJoinCallback result " << EOS_EResult_ToString(Data->ResultCode) << ", lobbyID = " << connectedLobbyInfo->_lobbyID << ", lobbyName = " << connectedLobbyInfo->_lobbyName << ", lobbyLevel = " << connectedLobbyInfo->_lobbyLevel);

		if(Data->ResultCode == EOS_EResult::EOS_Success)
		{
			RNDebug("Joined lobby successfully");

			connectedLobbyInfo->_status = EOSConnectedLobbyInfo::Status::Connected;
			connectedLobbyInfo->_lobbyID = new String(Data->LobbyId);

			EOS_Lobby_CopyLobbyDetailsHandleOptions copyOptions;
			copyOptions.ApiVersion = EOS_LOBBY_COPYLOBBYDETAILSHANDLE_API_LATEST;
			copyOptions.LocalUserId = world->GetUserID();
			copyOptions.LobbyId = Data->LobbyId;
			EOS_EResult copyDetailsResult = EOS_Lobby_CopyLobbyDetailsHandle(lobbyManager->_lobbyInterfaceHandle, &copyOptions, &connectedLobbyInfo->_lobbyDetails);
			if(copyDetailsResult == EOS_EResult::EOS_Success)
			{
				connectedLobbyInfo->_isHost = connectedLobbyInfo->GetLobbyOwnerID() == world->GetUserID();
				connectedLobbyInfo->RetrievePeers();
			}

			if(connectedLobbyInfo->_didJoinLobbyCallback)
			{
				connectedLobbyInfo->_didJoinLobbyCallback(EOSResult::Success, connectedLobbyInfo);
			}

			if(lobbyManager->_isVoiceEnabled && (lobbyManager->_audioReceivedCallback || lobbyManager->_audioBeforeSendCallback))
			{
				EOS_Lobby_GetRTCRoomNameOptions roomNameOptions = {};
				roomNameOptions.ApiVersion = EOS_LOBBY_GETRTCROOMNAME_API_LATEST;
				roomNameOptions.LobbyId = Data->LobbyId;
				roomNameOptions.LocalUserId = world->GetUserID();
				char roomNameBuffer[512];
				RN::uint32 roomNameLength = 512;
				EOS_EResult roomNameResult = EOS_Lobby_GetRTCRoomName(lobbyManager->_lobbyInterfaceHandle, &roomNameOptions, roomNameBuffer, &roomNameLength);
				if(roomNameResult == EOS_EResult::EOS_Success)
				{
					lobbyManager->AddLobbyAudioNotification(connectedLobbyInfo, world->GetUserID(), roomNameBuffer, true);
					lobbyManager->AddLobbyAudioNotification(connectedLobbyInfo, world->GetUserID(), roomNameBuffer, false);
					RNInfo("EOS voice audio notifications after join lobbyID=" << Data->LobbyId << " renderId=" << connectedLobbyInfo->_audioBeforeRenderNotificationID << " sendId=" << connectedLobbyInfo->_audioBeforeSendNotificationID);
				}
				else
				{
					RNInfo("EOS voice get RTC room name after join failed result=" << EOS_EResult_ToString(roomNameResult) << " lobbyID=" << Data->LobbyId);
				}
			}
			else
			{
				RNInfo("EOS voice skipped audio callback notification registration after join voiceEnabled=" << lobbyManager->_isVoiceEnabled << " hasAudioReceivedCallback=" << static_cast<bool>(lobbyManager->_audioReceivedCallback) << " hasAudioBeforeSendCallback=" << static_cast<bool>(lobbyManager->_audioBeforeSendCallback));
			}

			if(lobbyManager->_isVoiceEnabled && !lobbyManager->_useManualAudioInput)
			{
				EOS_RTCAudio_SetInputDeviceSettingsOptions audioInputSettings = {};
				audioInputSettings.ApiVersion = EOS_RTCAUDIO_SETINPUTDEVICESETTINGS_API_LATEST;
				audioInputSettings.LocalUserId = world->GetUserID();
				audioInputSettings.bPlatformAEC = EOS_TRUE;
				EOS_RTCAudio_SetInputDeviceSettings(lobbyManager->_rtcAudioInterfaceHandle, &audioInputSettings, nullptr, LobbyAudioOnSetInputDeviceSettingsCallback);
			}
		}
		else
		{
			RNInfo("Failed joining lobby: " << EOS_EResult_ToString(Data->ResultCode) << " voiceEnabled=" << lobbyManager->_isVoiceEnabled << " hasAudioReceivedCallback=" << static_cast<bool>(lobbyManager->_audioReceivedCallback) << " hasAudioBeforeSendCallback=" << static_cast<bool>(lobbyManager->_audioBeforeSendCallback));
			if(connectedLobbyInfo->_didJoinLobbyCallback)
			{
				if(Data->ResultCode == EOS_EResult::EOS_NoConnection || Data->ResultCode == EOS_EResult::EOS_TimedOut || Data->ResultCode == EOS_EResult::EOS_OperationWillRetry)
				{
					connectedLobbyInfo->_didJoinLobbyCallback(EOSResult::NoConnection, connectedLobbyInfo);
				}
				else if(Data->ResultCode == EOS_EResult::EOS_InvalidAuth)
				{
					connectedLobbyInfo->_didJoinLobbyCallback(EOSResult::NotLoggedIn, connectedLobbyInfo);
				}
				else
				{
					connectedLobbyInfo->_didJoinLobbyCallback(EOSResult::Other, connectedLobbyInfo);
				}
			}
			
			auto position = std::find(lobbyManager->_connectedLobbies.begin(), lobbyManager->_connectedLobbies.end(), connectedLobbyInfo);
			if(position != lobbyManager->_connectedLobbies.end())
			{
				lobbyManager->_connectedLobbies.erase(position);
			}
			SafeRelease(connectedLobbyInfo);
		}
	}

	void EOSLobbyManager::LobbyOnLeaveCallback(const EOS_Lobby_LeaveLobbyCallbackInfo *Data)
	{
		EOSConnectedLobbyInfo *connectedLobbyInfo = static_cast<EOSConnectedLobbyInfo *>(Data->ClientData);
		EOSWorld *world = EOSWorld::GetInstance();
		if(!world) return;
		EOSLobbyManager *lobbyManager = world->GetLobbyManager();
		if(!lobbyManager) return;

		RNInfo("LobbyOnLeaveCallback result " << EOS_EResult_ToString(Data->ResultCode) << ", lobbyID = " << connectedLobbyInfo->_lobbyID << ", lobbyName = " << connectedLobbyInfo->_lobbyName << ", lobbyLevel = " << connectedLobbyInfo->_lobbyLevel);

		if(Data->ResultCode == EOS_EResult::EOS_Success)
		{
			RNInfo("Left lobby successfully");
		}
		else if(Data->ResultCode == EOS_EResult::EOS_AlreadyPending)
		{
			RNDebug("Already leaving the lobby");
			return;
		}
		else
		{
			RNInfo("Failed leaving lobby");
		}
		
		lobbyManager->RemoveLobbyAudioNotifications(connectedLobbyInfo);
		connectedLobbyInfo->_status = EOSConnectedLobbyInfo::Status::Disconnected;
		SafeRelease(connectedLobbyInfo->_lobbyID);
		
		auto position = std::find(lobbyManager->_connectedLobbies.begin(), lobbyManager->_connectedLobbies.end(), connectedLobbyInfo);
		if(position != lobbyManager->_connectedLobbies.end())
		{
			lobbyManager->_connectedLobbies.erase(position);
		}
		SafeRelease(connectedLobbyInfo);
	}

	void EOSLobbyManager::LobbyOnMemberStatusReceived(const EOS_Lobby_LobbyMemberStatusReceivedCallbackInfo *Data)
	{
		EOSWorld *world = EOSWorld::GetInstance();
		if(!world) return;
		EOSLobbyManager *lobbyManager = world->GetLobbyManager();
		if(!lobbyManager) return;
		EOSConnectedLobbyInfo *connectedLobbyInfo = nullptr;
		String *lobbyID = new String(Data->LobbyId);
		for(auto lobby : lobbyManager->_connectedLobbies)
		{
			if(lobby->_lobbyID && lobby->_lobbyID->IsEqual(lobbyID)) //If the lobbyID is null, the player is likely already in the process of disconnecting
			{
				connectedLobbyInfo = lobby->Retain();
				break;
			}
		}
		SafeRelease(lobbyID);
		
		if(!connectedLobbyInfo)
		{
			RNError("Lobby not found");
			return;
		}

		RNInfo("Lobby member status received for " << Data->TargetUserId << " in lobby " << Data->LobbyId << " with status " << (size_t)Data->CurrentStatus);

		switch(Data->CurrentStatus)
		{
			case EOS_ELobbyMemberStatus::EOS_LMS_JOINED:
			{
				RNInfo("Member joined: " << Data->TargetUserId);
				connectedLobbyInfo->AddRemotePeer(Data->TargetUserId);
				if(connectedLobbyInfo->_associatedHost) connectedLobbyInfo->_associatedHost->LobbyMemberJoined(Data->TargetUserId);
				break;
			}
			case EOS_ELobbyMemberStatus::EOS_LMS_LEFT:
			{
				RNInfo("Member left: " << Data->TargetUserId);
				connectedLobbyInfo->RemoveRemotePeer(Data->TargetUserId);
				if(Data->TargetUserId == world->GetUserID())
				{
					if(connectedLobbyInfo->_associatedHost)
					{
						connectedLobbyInfo->_associatedHost->Disconnect();
					}
				}
				else
				{
					if(connectedLobbyInfo->_associatedHost)
					{
						connectedLobbyInfo->_associatedHost->LobbyMemberLeft(Data->TargetUserId);
					}
				}
				break;
			}
			case EOS_ELobbyMemberStatus::EOS_LMS_CLOSED:
			{
				RNInfo("Lobby closed: " << Data->TargetUserId);
				if(connectedLobbyInfo->_associatedHost)
				{
					connectedLobbyInfo->_associatedHost->Disconnect();
				}
				break;
			}
			case EOS_ELobbyMemberStatus::EOS_LMS_KICKED:
			case EOS_ELobbyMemberStatus::EOS_LMS_DISCONNECTED:
			{
				RNInfo("Member disconnected from lobby: " << Data->TargetUserId);
				connectedLobbyInfo->RemoveRemotePeer(Data->TargetUserId);
				if(Data->TargetUserId == world->GetUserID())
				{
					if(connectedLobbyInfo->_associatedHost)
					{
						connectedLobbyInfo->_associatedHost->Disconnect();
					}
				}
				else
				{
					if(connectedLobbyInfo->_associatedHost)
					{
						connectedLobbyInfo->_associatedHost->LobbyMemberLeft(Data->TargetUserId);
					}
				}
				break;
			}
			case EOS_ELobbyMemberStatus::EOS_LMS_PROMOTED:
			{
				RNInfo("Host migrating to: " << Data->TargetUserId);
				connectedLobbyInfo->_isHost = world->GetUserID() == Data->TargetUserId;
				
				if(connectedLobbyInfo->_associatedHost)
				{
					EOSP2PClient *p2pClient = connectedLobbyInfo->_associatedHost->Downcast<EOSP2PClient>();
					if(p2pClient)
					{
						p2pClient->MigrateHost(Data->TargetUserId);
					}

					NotificationManager::GetSharedInstance()->PostNotification(kRNHostMigrated, nullptr);
				}
				break;
			}
			
			default:
				break;
		}
		
		SafeRelease(connectedLobbyInfo);
	}

	void EOSLobbyManager::LobbyOnKickMemberCallback(const EOS_Lobby_KickMemberCallbackInfo *Data)
	{
		RNInfo("LobbyOnKickMemberCallback result " << EOS_EResult_ToString(Data->ResultCode) << ", lobbyID = " << Data->LobbyId);

		if(Data->ResultCode == EOS_EResult::EOS_Success)
		{
			RNDebug("Kicked user successfully");
		}
		else
		{
			RNDebug("Failed kicking user");
		}
	}

	void EOSLobbyManager::LobbyAudioOnBeforeSendCallback(const EOS_RTCAudio_AudioBeforeSendCallbackInfo *Data)
	{
		LockGuard<RecursiveLockable> lock(_audioCallbackLock);
		EOSLobbyManager *lobbyManager = _audioCallbackManager;
		if(!lobbyManager || !lobbyManager->_audioBeforeSendCallback) return;
		auto registration = lobbyManager->_audioCallbackLobbies.find(reinterpret_cast<uintptr_t>(Data->ClientData));
		if(registration == lobbyManager->_audioCallbackLobbies.end()) return;
		StrongRef<EOSConnectedLobbyInfo> connectedLobbyInfo(registration->second);
		auto callback = lobbyManager->_audioBeforeSendCallback;
		callback(Data->Buffer->SampleRate, Data->Buffer->Channels, Data->Buffer->FramesCount, Data->Buffer->Frames, connectedLobbyInfo.Get());
	}

	void EOSLobbyManager::LobbyAudioOnBeforeRenderCallback(const EOS_RTCAudio_AudioBeforeRenderCallbackInfo *Data)
	{
		LockGuard<RecursiveLockable> lock(_audioCallbackLock);
		EOSLobbyManager *lobbyManager = _audioCallbackManager;
		if(!lobbyManager || !lobbyManager->_audioReceivedCallback) return;
		auto registration = lobbyManager->_audioCallbackLobbies.find(reinterpret_cast<uintptr_t>(Data->ClientData));
		if(registration == lobbyManager->_audioCallbackLobbies.end()) return;
		StrongRef<EOSConnectedLobbyInfo> connectedLobbyInfo(registration->second);
		EOSWorld *world = EOSWorld::GetInstance();
		if(!world) return;
		auto callback = lobbyManager->_audioReceivedCallback;
		AutoreleasePool pool;
		const RN::String *eosUserID = Data->ParticipantId ? world->GetUserIDString(Data->ParticipantId) : nullptr;
		callback(eosUserID, Data->Buffer->SampleRate, Data->Buffer->Channels, Data->Buffer->FramesCount, Data->Buffer->Frames, connectedLobbyInfo.Get());
	}

	void EOSLobbyManager::LobbyAudioOnUpdateSendingCallback(const EOS_RTCAudio_UpdateSendingCallbackInfo *Data)
	{
		if(!Data)
		{
			RNInfo("EOS voice update sending callback received null data");
			return;
		}

		if(Data->ResultCode != EOS_EResult::EOS_Success)
		{
			RNInfo("EOS voice update sending failed result=" << EOS_EResult_ToString(Data->ResultCode));
		}
	}

	void EOSLobbyManager::LobbyAudioOnSetInputDeviceSettingsCallback(const EOS_RTCAudio_OnSetInputDeviceSettingsCallbackInfo *Data)
	{
		if(!Data)
		{
			RNInfo("EOS voice set input device settings callback received null data");
			return;
		}

		if(Data->ResultCode != EOS_EResult::EOS_Success)
		{
			RNInfo("EOS voice set input device settings failed result=" << EOS_EResult_ToString(Data->ResultCode));
		}
	}
} // namespace RN
