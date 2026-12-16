// Copyright (c) 2010 Martin Knafve / hMailServer.com.
// http://www.hmailserver.com

using System;
using System.Linq;
using System.Text.RegularExpressions;
using hMailServer;
using NUnit.Framework;
using RegressionTests.Infrastructure;
using RegressionTests.Shared;

namespace RegressionTests.Details.IMAP
{
   /// <summary>
   ///    How a FETCH waiting for the client handles messages other sessions expunge meanwhile.
   ///    Explicit, since each test moves 20 MB. IMAP.Fetch covers the waiting and flag changes.
   /// </summary>
   [TestFixture]
   [Explicit("Detail test - run manually.")]
   [Category("Details")]
   public class FetchBackpressureTests : TestFixtureBase
   {
      private const int MessageCount = 20;

      private static readonly string Message =
         "Subject: Test\r\n\r\n" + string.Concat(Enumerable.Repeat(new string('x', 1022) + "\r\n", 1024));

      private Account _account;

      [SetUp]
      public void CreateAccount()
      {
         _account = SingletonProvider<TestSetup>.Instance.AddAccount(_domain, "test@example.test", "test");
      }

      // Without PEEK, FETCH marks each message \Seen when it reads it.
      private bool IsSeen(int index)
      {
         return _account.IMAPFolders.get_ItemByName("INBOX").Messages[index].get_Flag(eMessageFlag.eMFSeen);
      }

      private ImapClientSimulator ConnectWithLargeMessages()
      {
         var sim = new ImapClientSimulator();
         sim.ConnectAndLogon(_account.Address, "test");
         for (int i = 0; i < MessageCount; i++)
            sim.Append("INBOX", Message);
         sim.SelectFolder("INBOX");
         return sim;
      }

      // UID FETCH ignores expunged messages (RFC 3501 6.4.8), FETCH reports them.
      [TestCase("FETCH", "A17 NO [EXPUNGEISSUED]")]
      [TestCase("UID FETCH", "A17 OK UID completed")]
      [Description("A message expunged by another session while FETCH waits for the client is not read, and the next command is answered after the FETCH.")]
      public void FetchWaitingForTheClientSkipsMessageExpungedMeanwhile(string command, string completed)
      {
         var sim = ConnectWithLargeMessages();

         sim.SendRaw("A17 " + command + " 1:* BODY[]\r\nA18 NOOP\r\n");
         Assert.IsTrue(Poll.Until(TimeSpan.FromSeconds(10), () => IsSeen(0)), "The FETCH did not start.");

         var other = new ImapClientSimulator();
         other.ConnectAndLogon(_account.Address, "test");
         other.SelectFolder("INBOX");
         Assert.IsTrue(other.SetDeletedFlag(MessageCount));
         Assert.IsTrue(other.Expunge());
         other.Disconnect();

         var result = sim.ReceiveTaggedResponse("A18", TimeSpan.FromSeconds(60));
         Assert.AreEqual(MessageCount - 1, Regex.Matches(result, @"BODY\[\] \{\d+\}").Count);

         var tail = result.Substring(Math.Max(0, result.Length - 1000));
         StringAssert.Contains("\r\n" + completed, tail);
         StringAssert.Contains("\r\nA18 OK", tail);
         Assert.Less(tail.IndexOf("\r\n" + completed), tail.IndexOf("\r\nA18 OK"), tail);

         sim.Disconnect();
      }
   }
}
