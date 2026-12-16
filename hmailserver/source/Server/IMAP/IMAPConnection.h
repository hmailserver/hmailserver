// Copyright (c) 2010 Martin Knafve / hMailServer.com.  
// http://www.hmailserver.com

#pragma once


#include "IMAPNotificationClient.h"
#include "IMAPResult.h"
#include "../common/TCPIP/TCPConnection.h"


using namespace std;

namespace HM
{

   class IMAPCommand;
   class IMAPFolders;
   class IMAPFolder;
   class IMAPCommandArgument;
   class Message;
   class Messages;
   class IMAPFolderView;
   class IMAPMailboxChangeNotifier;
   class IMailboxChangeClient;

   class IMAPClientCommand
   {

   public:
      String Command;
      String Tag;
      String EntireLine;
      
      std::vector<String> vecLiteralData;
   };

   class IMAPConnection : public TCPConnection
   {
   public:
      IMAPConnection(ConnectionSecurity connection_security,
         boost::asio::io_context& io_context, 
         boost::asio::ssl::context& context);
	   virtual ~IMAPConnection();
      void Initialize();

      enum eIMAPCommandType
      {
         IMAP_UNKNOWN = 0,
         IMAP_CAPABILITY = 101,
         IMAP_LOGIN = 102,
         IMAP_LIST = 103,
         IMAP_LSUB = 104,
         IMAP_SELECT = 105,
         IMAP_FETCH = 106,
         IMAP_UID = 107,
         IMAP_LOGOUT = 108,
         IMAP_NOOP = 109,
         IMAP_SUBSCRIBE = 110,
         IMAP_CREATE = 111,
         IMAP_EXPUNGE = 112,
         IMAP_DELETE = 113,
         IMAP_UNSUBSCRIBE = 114,
         IMAP_STATUS = 115,
         IMAP_CLOSE = 116,
         IMAP_APPEND = 117,
         IMAP_STORE = 118,
         IMAP_RENAME = 119,
         IMAP_COPY = 120,
         IMAP_EXAMINE = 121,
         IMAP_SEARCH = 122,
         IMAP_AUTHENTICATE = 123,
         IMAP_CHECK = 124,
         IMAP_GETQUOTAROOT = 125,
         IMAP_GETQUOTA = 126,
         IMAP_SORT = 127,
         IMAP_IDLE = 128,
         IMAP_MYRIGHTS = 129,
         IMAP_NAMESPACE = 130,
         IMAP_GETACL = 131,
         IMAP_SETACL = 132,
         IMAP_DELETEACL = 133,
         IMAP_LISTRIGHTS = 134,
         IMAP_STARTTLS = 135
      };

      void ParseData(const AnsiString &Request);
      void ParseData(std::shared_ptr<ByteBuffer> pByteBuffer);
      void SendAsciiData(const AnsiString & sData);
      
      std::shared_ptr<const Account> GetAccount() { return account_; }
      
      void RefreshIMAPFolders();
      void NotifyFolderChange(eIMAPCommandType active_command);
      
      std::shared_ptr<IMAPFolders> GetAccountFolders() const { return imap_folders_;}
      std::shared_ptr<IMAPFolders> GetPublicFolders() const { return public_imap_folders_;}
      
      std::shared_ptr<IMAPFolder> GetFolderByFullPath(const String &sFolderName);
      std::shared_ptr<IMAPFolder> GetFolderByFullPath(std::vector<String> &vecFolderPath);

      // Folder and idle state is read by notification clients running on other connections'
      // threads, so every accessor below takes state_mutex_.
      typedef boost::lock_guard<boost::recursive_mutex> StateLock;
      boost::recursive_mutex& GetStateMutex() const { return state_mutex_; }

      std::shared_ptr<IMAPFolder> GetCurrentFolder() const;

      // This session's view of the selected folder. Null when no folder is selected.
      std::shared_ptr<IMAPFolderView> GetCurrentFolderView() const;

      bool CheckPermission(std::shared_ptr<IMAPFolder> pFolder, int iPermission);
      void CheckFolderPermissions(std::shared_ptr<IMAPFolder> pFolder, bool &readAccess, bool &writeAccess);

      void CloseCurrentFolder();
      void SetCurrentFolder(std::shared_ptr<IMAPFolder> pFolder, bool readOnly, std::shared_ptr<Messages> messages);
   
      void SendResponseString(const String &sTag, const String &sResponse, const String &sMessage);

      bool GetIsIdling() const;
      void SetIsIdling(bool bNewVal);

      void SetDelayedChangeNotification(std::shared_ptr<ChangeNotification> pNotification);

      void Login(std::shared_ptr<const Account> account);
      void Logout(const String &goodbyeMessage);
  
      bool IsAuthenticated();
      bool GetCurrentFolderReadOnly() const;

      std::shared_ptr<IMAPNotificationClient> GetNotificationClient() {return notification_client_;}

      void StartHandshake();
	 
      void SetRecentMessages(const std::set<__int64> &messages);
      void AddRecentMessage(__int64 message_id);
      void RemoveRecentMessages(const std::vector<__int64> &message_ids);
      bool IsRecentMessage(__int64 message_id) const;
      size_t GetRecentMessageCount() const;


      void SetCommandBuffer(const String &sval);

      // Continues a command that returned ResultPending once its responses have been sent.
      // The connection holds the function, so the function must not hold the connection.
      typedef std::function<IMAPResult(std::shared_ptr<IMAPConnection>)> CommandContinuation;
      void SetCommandContinuation(const String &tag, CommandContinuation continuation);

   protected:

      virtual void OnConnected();
      virtual void OnHandshakeCompleted();
      virtual void OnHandshakeFailed() {};
      virtual AnsiString GetCommandSeparator() const;

      void LogClientCommand_(const String &sClientData);
      
      virtual void OnExcessiveDataReceived();
      virtual void OnConnectionTimeout();
      virtual void LogSentData(const AnsiString &log_data);
      virtual void OnDataSent();

      eIMAPCommandType GetCommandType(String & sCommand);

      std::map<eIMAPCommandType, std::shared_ptr<IMAPCommand> > mapCommandHandlers;
      std::map<eIMAPCommandType, std::shared_ptr<IMAPCommand> > mapStaticHandlers;

   private:

      std::set<__int64> recent_messages_;

      bool InternalParseData(const AnsiString &Request);
      void SendBanner_();
      void SetAccount_(std::shared_ptr<const Account> account) { account_ = account; }

      void Disconnect_();
      bool IsReceivingLiteralDataForLoginCommand_() const;

      bool AskForLiteralData_(const String &sInput);

      void EndIdleMode_();
      int GetLiteralSize_(const String &sCommand);

      bool AnswerCommand(std::shared_ptr<IMAPClientCommand> command);

      // Finishes a command: sends NO or BAD, or the delayed notification after OK. Returns true
      // if the next command should be read.
      bool HandleCommandResult_(const String &sCommandTag, const IMAPResult &result);

      std::shared_ptr<const Account> account_;

      String continuation_tag_;
      CommandContinuation continuation_;

      std::shared_ptr<IMAPFolders> imap_folders_;
      std::shared_ptr<IMAPFolders> public_imap_folders_;

      std::shared_ptr<ChangeNotification> delayed_change_notification_;

      mutable boost::recursive_mutex state_mutex_;

      // Folder info
      std::shared_ptr<IMAPFolder> current_folder_;
      std::shared_ptr<IMAPFolderView> current_folder_view_;
      bool current_folder_read_only_;

      String command_buffer_;
      bool is_idling_;

      static const int MaxUnauthenticatedCommandSize = 65536;
      static const int MaxAuthenticatedCommandSize = 1048576;

      int literal_data_to_receive_;
      String literal_buffer_;

      bool pending_disconnect_;

      std::shared_ptr<IMAPNotificationClient> notification_client_;

      int log_level_;
   };
   
}
