// Copyright (c) 2010 Martin Knafve / hMailServer.com.  
// http://www.hmailserver.com

#pragma once

#include "IMAPCommand.h"
#include "IMAPFolderView.h"

namespace HM
{
   class IMAPFolderView;
   class Messages;

   // What to do when a message set names a message which another session has expunged.
   enum class MissingMessagePolicy
   {
      // Skip it. Required for the UID variants (RFC 3501 6.4.8).
      Ignore,
      // Act on the messages which do exist, then fail the command (RFC 2180 4.1.3).
      ReportAfterActing,
      // Fail without acting on any of the messages.
      FailBeforeActing,
   };

   class IMAPCommandRangeAction : public IMAPCommand  
   {
   public:
	   IMAPCommandRangeAction();
	   virtual ~IMAPCommandRangeAction();

      void SetIsUID(bool bIsUID);
      
      IMAPResult ExecuteCommand(std::shared_ptr<IMAPConnection> pConnection, std::shared_ptr<IMAPCommandArgument> pArgument) {return IMAPResult();}
      IMAPResult DoForMails(std::shared_ptr<IMAPConnection> pConnection, const String &sMailNos, const std::shared_ptr<IMAPCommandArgument> pArgument);

      // Runs DoForMails and sends "<tag> OK <completed>" if it succeeds. If the command pauses,
      // the connection continues it once the responses have been sent.
      static IMAPResult Run(std::shared_ptr<IMAPConnection> pConnection, std::shared_ptr<IMAPCommandRangeAction> command, const String &sMailNos, std::shared_ptr<IMAPCommandArgument> pArgument, const String &completed);

   protected:

      bool GetIsUID();
      virtual IMAPResult DoAction(std::shared_ptr<IMAPConnection> pConnection, int messageIndex, std::shared_ptr<Message> pMessage, const std::shared_ptr<IMAPCommandArgument> pArgument) = 0;

      // Override and return true if DoAction updates the message. Such commands are given the
      // objects the collection holds rather than copies of them.
      virtual bool UsesLiveMessages() const { return false; }

      virtual MissingMessagePolicy GetMissingMessagePolicy() const { return MissingMessagePolicy::Ignore; }

      // Called after each message. Return true to wait until the responses queued so far are
      // sent before the next message. Only commands started by Run may pause.
      virtual bool ShouldPause() { return false; }

   private:

      // Translates a message set into this session's messages, as (sequence number, entry).
      std::vector<std::pair<int, IMAPViewEntry>> ResolveTargets_(std::shared_ptr<IMAPFolderView> view, const String &sMailNos);

      // Acts on the messages from next_target_ on.
      IMAPResult ContinueForMails_(std::shared_ptr<IMAPConnection> pConnection);

      // Looks up the next messages again, after a pause.
      void ResolveNext_(std::shared_ptr<IMAPConnection> pConnection);
      static const size_t ResolveWindow = 1000;

      // Frees what the command held between pauses, once it has finished.
      void ReleaseState_();

      static IMAPResult Complete_(std::shared_ptr<IMAPConnection> pConnection, std::shared_ptr<IMAPCommandRangeAction> command, std::shared_ptr<IMAPCommandArgument> pArgument, const String &completed, const IMAPResult &result);

      bool is_uid_;

      // The command between pauses.
      bool may_pause_;
      std::vector<std::pair<int, IMAPViewEntry>> targets_;
      std::map<__int64, std::shared_ptr<Message>> resolved_messages_;
      std::shared_ptr<IMAPCommandArgument> argument_;
      size_t next_target_;

      // Targets before this index are in resolved_messages_.
      size_t resolved_until_;

      // The collection resolved_messages_ was looked up in, and its removal count then.
      std::shared_ptr<Messages> resolved_from_;
      unsigned __int64 resolved_removal_count_;
      bool any_missing_;
      MissingMessagePolicy policy_;
   };

}
