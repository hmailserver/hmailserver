// Copyright (c) 2010 Martin Knafve / hMailServer.com.
// http://www.hmailserver.com

#include "stdafx.h"
#include "IMAPCommandRangeAction.h"
#include "IMAPConnection.h"
#include "IMAPFolderView.h"
#include "../Common/BO/Messages.h"
#include "../Common/BO/Message.h"
#include "../Common/BO/IMAPFolder.h"


#ifdef _DEBUG
#define DEBUG_NEW new(_NORMAL_BLOCK, __FILE__, __LINE__)
#define new DEBUG_NEW
#endif

namespace HM
{
   IMAPCommandRangeAction::IMAPCommandRangeAction() :
      is_uid_(false),
      may_pause_(false),
      next_target_(0),
      resolved_until_(0),
      resolved_removal_count_(0),
      any_missing_(false),
      policy_(MissingMessagePolicy::Ignore)
   {

   }

   IMAPCommandRangeAction::~IMAPCommandRangeAction()
   {

   }

   void
   IMAPCommandRangeAction::SetIsUID(bool bIsUID)
   {
      is_uid_ = bIsUID;
   }

   bool
   IMAPCommandRangeAction::GetIsUID()
   {
      return is_uid_;
   }

   IMAPResult
   IMAPCommandRangeAction::DoForMails(std::shared_ptr<IMAPConnection> pConnection, const String &sMailNos, std::shared_ptr<IMAPCommandArgument> pArgument)
   {
      auto view = pConnection->GetCurrentFolderView();

      if (!view)
         return IMAPResult(IMAPResult::ResultNo, "No folder selected.");

      // The message numbers are resolved against this session's view, so they mean the same
      // messages they meant when the client was told about them, regardless of what other
      // sessions have done to the folder since.
      targets_ = ResolveTargets_(view, sMailNos);

      if (targets_.empty())
         return IMAPResult();

      std::set<__int64> message_ids;
      for (const auto &target : targets_)
         message_ids.insert(target.second.message_id);

      auto messages = pConnection->GetCurrentFolder()->GetMessages();

      // Read before the lookup, so a removal during it is noticed on resume.
      resolved_from_ = messages;
      resolved_removal_count_ = messages->GetRemovalCount();

      if (UsesLiveMessages())
      {
         // The caller updates the message, so it needs the objects the collection holds.
         resolved_messages_ = messages->GetItemsByIds(message_ids);
      }
      else
      {
         resolved_messages_ = messages->GetCopyByIds(message_ids);
      }

      /*
         A message which is in this session's view but no longer in the folder has been
         expunged by another session. The client hasn't been told yet - it's told the next
         time we're allowed to send an EXPUNGE - so how the command reacts depends on how it's
         addressed. The UID variants ignore it (RFC 3501 6.4.8), the others report it.
      */
      policy_ = is_uid_ ? MissingMessagePolicy::Ignore : GetMissingMessagePolicy();

      any_missing_ = false;

      for (const auto &target : targets_)
      {
         if (resolved_messages_.find(target.second.message_id) != resolved_messages_.end())
            continue;

         view->MarkVanished(target.second.message_id);
         any_missing_ = true;
      }

      if (any_missing_ && policy_ == MissingMessagePolicy::FailBeforeActing)
         return IMAPResult(IMAPResult::ResultNo, "[EXPUNGEISSUED] Some of the messages no longer exist.");

      argument_ = pArgument;
      next_target_ = 0;
      resolved_until_ = targets_.size();

      return ContinueForMails_(pConnection);
   }

   IMAPResult
   IMAPCommandRangeAction::ContinueForMails_(std::shared_ptr<IMAPConnection> pConnection)
   {
      while (next_target_ < targets_.size())
      {
         if (next_target_ >= resolved_until_)
            ResolveNext_(pConnection);

         const auto &target = targets_[next_target_++];
         auto iter = resolved_messages_.find(target.second.message_id);

         if (iter == resolved_messages_.end())
            continue;

         IMAPResult result = DoAction(pConnection, target.first, (*iter).second, argument_);

         if (result.GetResult() != IMAPResult::ResultOK)
            return result;

         // The queued responses are released only after this handler returns.
         if (may_pause_ && next_target_ < targets_.size() && ShouldPause())
            return IMAPResult(IMAPResult::ResultPending, "");
      }

      if (any_missing_ && policy_ == MissingMessagePolicy::ReportAfterActing)
         return IMAPResult(IMAPResult::ResultNo, "[EXPUNGEISSUED] Some of the messages no longer exist.");

      return IMAPResult();
   }

   void
   IMAPCommandRangeAction::ResolveNext_(std::shared_ptr<IMAPConnection> pConnection)
   {
      // A window, so a command that pauses often doesn't copy the rest of the folder each time.
      size_t end = std::min(targets_.size(), next_target_ + ResolveWindow);

      std::set<__int64> message_ids;
      for (size_t i = next_target_; i < end; i++)
         message_ids.insert(targets_[i].second.message_id);

      resolved_until_ = end;

      auto messages = pConnection->GetCurrentFolder()->GetMessages();
      resolved_from_ = messages;
      resolved_removal_count_ = messages->GetRemovalCount();
      resolved_messages_ = UsesLiveMessages() ? messages->GetItemsByIds(message_ids) : messages->GetCopyByIds(message_ids);

      auto view = pConnection->GetCurrentFolderView();
      for (__int64 message_id : message_ids)
      {
         if (resolved_messages_.find(message_id) != resolved_messages_.end())
            continue;

         view->MarkVanished(message_id);
         any_missing_ = true;
      }
   }

   IMAPResult
   IMAPCommandRangeAction::Run(std::shared_ptr<IMAPConnection> pConnection, std::shared_ptr<IMAPCommandRangeAction> command, const String &sMailNos, std::shared_ptr<IMAPCommandArgument> pArgument, const String &completed)
   {
      command->may_pause_ = true;

      IMAPResult result = command->DoForMails(pConnection, sMailNos, pArgument);
      return Complete_(pConnection, command, pArgument, completed, result);
   }

   IMAPResult
   IMAPCommandRangeAction::Complete_(std::shared_ptr<IMAPConnection> pConnection, std::shared_ptr<IMAPCommandRangeAction> command, std::shared_ptr<IMAPCommandArgument> pArgument, const String &completed, const IMAPResult &result)
   {
      if (result.GetResult() == IMAPResult::ResultPending)
      {
         // The connection holds the continuation, so it must not hold the connection.
         pConnection->SetCommandContinuation(pArgument->Tag(), [command, pArgument, completed](std::shared_ptr<IMAPConnection> connection)
         {
            // Look the messages up again only if some may have been expunged meanwhile, since
            // a lookup walks the whole folder.
            auto messages = connection->GetCurrentFolder()->GetMessages();
            if (messages != command->resolved_from_ || messages->GetRemovalCount() != command->resolved_removal_count_)
               command->resolved_until_ = command->next_target_;

            return Complete_(connection, command, pArgument, completed, command->ContinueForMails_(connection));
         });
      }
      else
      {
         // The UID command keeps the command object until the next UID command.
         command->ReleaseState_();

         if (result.GetResult() == IMAPResult::ResultOK)
            pConnection->SendAsciiData(pArgument->Tag() + " OK " + completed + "\r\n");
      }

      return result;
   }

   void
   IMAPCommandRangeAction::ReleaseState_()
   {
      targets_.clear();
      targets_.shrink_to_fit();
      resolved_messages_.clear();
      resolved_from_.reset();
      argument_.reset();
   }

   std::vector<std::pair<int, IMAPViewEntry>>
   IMAPCommandRangeAction::ResolveTargets_(std::shared_ptr<IMAPFolderView> view, const String &sMailNos)
   {
      std::vector<std::pair<int, IMAPViewEntry>> targets;

      std::vector<String> sSplitted = StringParser::SplitString(sMailNos, ",");

      for (String sCur : sSplitted)
      {
         long lColonPos = sCur.Find(_T(":"));

         String sFirstPart = lColonPos >= 0 ? sCur.Mid(0, lColonPos) : sCur;
         String sSecondPart = lColonPos >= 0 ? sCur.Mid(lColonPos + 1) : sCur;

         bool endIsWildcard = sSecondPart == _T("*");

         if (is_uid_)
         {
            unsigned int startUID = _ttoi(sFirstPart);
            unsigned int endUID = endIsWildcard ? UINT_MAX : _ttoi(sSecondPart);

            if (lColonPos >= 0)
            {
               for (const auto &entry : view->GetEntriesByUIDRange(startUID, endUID))
                  targets.push_back(entry);
            }
            else
            {
               int sequence = 0;
               IMAPViewEntry entry;

               if (view->GetEntryByUID(startUID, sequence, entry))
                  targets.push_back(std::make_pair(sequence, entry));
            }
         }
         else
         {
            int startIndex = _ttoi(sFirstPart);
            int endIndex = endIsWildcard ? -1 : _ttoi(sSecondPart);

            if (lColonPos >= 0)
            {
               for (const auto &entry : view->GetEntriesBySequenceRange(startIndex, endIndex))
                  targets.push_back(entry);
            }
            else
            {
               IMAPViewEntry entry;

               if (view->GetEntryBySequence(startIndex, entry))
                  targets.push_back(std::make_pair(startIndex, entry));
            }
         }
      }

      return targets;
   }
}
