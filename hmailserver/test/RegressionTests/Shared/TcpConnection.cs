// Copyright (c) 2010 Martin Knafve / hMailServer.com.  
// http://www.hmailserver.com

using System;
using System.Collections.Generic;
using System.IO;
using System.Net;
using System.Net.Security;
using System.Net.Sockets;
using System.Security.Authentication;
using System.Security.Cryptography.X509Certificates;
using System.Text;
using System.Threading;

namespace RegressionTests.Shared
{
   /// <summary>
   ///    Summary description for ClientSocket.
   /// </summary>
   public class TcpConnection : IDisposable
   {
      // Not SslProtocols.Default: that means SSL 3.0 and TLS 1.0, both of which Schannel
      // has disabled since Windows Server 2022, so requesting them fails the handshake
      // before it starts.
      public const SslProtocols DefaultSslProtocols = SslProtocols.Tls12;

      private readonly SslProtocols _sslProtocols = DefaultSslProtocols;

      private SslStream _sslStream;
      private TcpClient _tcpClient;

      public TcpConnection()
      {
      }

      public TcpConnection(bool useSSL)
         : this(useSSL, DefaultSslProtocols)

      {
         IsSslConnection = useSSL;
      }

      public TcpConnection(bool useSSL, SslProtocols protocols)
      {
         IsSslConnection = useSSL;
         _sslProtocols = protocols;
      }

      public TcpConnection(TcpClient client)
      {
         _tcpClient = client;
      }

      public bool IsConnected => _tcpClient != null && _tcpClient.Connected;

      public bool IsSslConnection { get; private set; }

      public void Dispose()
      {
         Disconnect();
      }

      public bool Connect(int iPort)
      {
         return Connect(IPAddress.Parse("127.0.0.1"), iPort);
      }

      public bool Connect(IPAddress ipaddress, int iPort)
      {
         if (ipaddress == null)
            throw new ArgumentNullException("ipaddress");

         try
         {
            _tcpClient = new TcpClient(ipaddress.AddressFamily);

            var result = _tcpClient.BeginConnect(ipaddress, iPort, null, null);

            var success = result.AsyncWaitHandle.WaitOne(TimeSpan.FromSeconds(10), false);

            if (!success) return false;

            if (!_tcpClient.Connected) return false;
         }
         catch
         {
            return false;
         }

         _tcpClient.Client.Blocking = true;

         if (IsSslConnection)
            HandshakeAsClient();

         return true;
      }

      public bool IsPortOpen(int iPort)
      {
         if (!Connect(iPort))
            return false;

         try
         {
            for (var i = 0; i < 40; i++)
            {
               if (_tcpClient.Available > 0)
                  return true;

               Thread.Sleep(25);
            }
         }
         finally
         {
            Disconnect();
         }

         return false;
      }

      public void Disconnect()
      {
         if (IsSslConnection)
            _sslStream.Close();

         if (_tcpClient != null)
            _tcpClient.Close();
      }

      /// <summary>
      ///    Closes the sending half of the connection, so that the server sees the end of the
      ///    stream but can still send its response.
      /// </summary>
      public void ShutdownSend()
      {
         _tcpClient.Client.Shutdown(SocketShutdown.Send);
      }

      public void HandshakeAsClient()
      {
         // Create an SSL stream that will close the client's stream.
         _sslStream = new SslStream(_tcpClient.GetStream(), false,
            ValidateServerCertificate, null);

         _sslStream.AuthenticateAsClient("localhost", null, _sslProtocols, false);

         IsSslConnection = true;
      }

      public void HandshakeAsServer(X509Certificate2 certificate)
      {
         // Create an SSL stream that will close the client's stream.
         _sslStream = new SslStream(_tcpClient.GetStream(), false,
            ValidateServerCertificate, null);

         _sslStream.AuthenticateAsServer(certificate, false, _sslProtocols, false);

         IsSslConnection = true;
      }

      public string SendAndReceive(string sData)
      {
         Send(sData);
         return Receive();
      }

      public void Send(string s)
      {
         if (!_tcpClient.Connected)
            throw new InvalidOperationException("Connection closed - Unable to send data.");

         if (IsSslConnection)
         {
            var message = Encoding.UTF8.GetBytes(s);
            _sslStream.Write(message);
            _sslStream.Flush();
         }
         else
         {
            var buf = Encoding.UTF8.GetBytes(s);
            var stream = _tcpClient.GetStream();

            stream.Write(buf, 0, buf.Length);
         }
      }

      public string ReadUntil(string text)
      {
         return ReadUntil(text, TimeSpan.FromSeconds(10));
      }

      public string ReadUntil(string text, TimeSpan timeout)
      {
         var stopTime = DateTime.Now + timeout;

         var result = Receive();

         while (DateTime.Now < stopTime)
         {
            if (result.Contains(text))
               return result;

            if (!_tcpClient.Connected)
               return "";

            result += Receive();

            Thread.Sleep(10);
         }

         throw new TimeoutException("Timeout while waiting for server response: " + text);
      }


      public string ReadUntil(List<string> possibleReplies)
      {
         var result = Receive();

         for (var i = 0; i < 1000; i++)
         {
            foreach (var s in possibleReplies)
               if (result.Contains(s))
                  return result;

            Thread.Sleep(10);

            result += Receive();
         }

         throw new InvalidOperationException("Timeout while waiting for server response");
      }

      public string Receive()
      {
         var messageData = new StringBuilder();

         var buffer = new byte[2048];
         int bytesRead;

         if (IsSslConnection)
            do
            {
               if (!_sslStream.CanRead)
                  return "";

               bytesRead = _sslStream.Read(buffer, 0, buffer.Length);
               var decoder = Encoding.UTF8.GetDecoder();
               var chars = new char[decoder.GetCharCount(buffer, 0, bytesRead)];
               decoder.GetChars(buffer, 0, bytesRead, chars, 0);
               messageData.Append(chars);
            } while (_tcpClient.Available > 0);
         else
            do
            {
               var stream = _tcpClient.GetStream();

               if (!stream.CanRead)
                  return "";

               bytesRead = stream.Read(buffer, 0, buffer.Length);
               var chars = Encoding.ASCII.GetChars(buffer);
               var s = new string(chars, 0, bytesRead);
               messageData.Append(s);
            } while (_tcpClient.Available > 0);

         return messageData.ToString();
      }

      /// <summary>
      ///    Receives the available data. Latin-1 keeps each byte as one char, so 8-bit bytes and octet counts are kept.
      /// </summary>
      public string Receive(Encoding encoding)
      {
         var messageData = new StringBuilder();
         var buffer = new byte[2048];

         do
         {
            Stream stream = IsSslConnection ? (Stream) _sslStream : _tcpClient.GetStream();

            if (!stream.CanRead)
               return "";

            var bytesRead = stream.Read(buffer, 0, buffer.Length);
            messageData.Append(encoding.GetString(buffer, 0, bytesRead));
         } while (_tcpClient.Available > 0);

         return messageData.ToString();
      }

      /// <summary>
      ///    Like Receive(Encoding), but throws a TimeoutException if no data arrives within the timeout.
      /// </summary>
      public string Receive(Encoding encoding, TimeSpan timeout)
      {
         _tcpClient.ReceiveTimeout = Math.Max(1, (int) timeout.TotalMilliseconds);

         try
         {
            return Receive(encoding);
         }
         catch (IOException e) when ((e.InnerException as SocketException)?.SocketErrorCode == SocketError.TimedOut)
         {
            throw new TimeoutException("No data received within " + timeout, e);
         }
         finally
         {
            _tcpClient.ReceiveTimeout = 0;
         }
      }

      /// <summary>
      ///    Waits for the remote end to close the connection. Data received meanwhile is discarded.
      ///    Returns false if the connection is still open when the timeout expires.
      /// </summary>
      public bool WaitForDisconnect(TimeSpan timeout)
      {
         var stopTime = DateTime.Now + timeout;
         var buffer = new byte[2048];

         _tcpClient.ReceiveTimeout = (int) timeout.TotalMilliseconds;

         try
         {
            var stream = _tcpClient.GetStream();

            while (DateTime.Now < stopTime)
            {
               if (stream.Read(buffer, 0, buffer.Length) == 0)
                  return true;
            }

            return false;
         }
         catch (IOException e)
         {
            var socketException = e.InnerException as SocketException;
            return socketException == null || socketException.SocketErrorCode != SocketError.TimedOut;
         }
      }

      public bool Peek()
      {
         return _tcpClient.Available > 0;
      }

      // The following method is invoked by the RemoteCertificateValidationDelegate.
      public static bool ValidateServerCertificate(
         object sender,
         X509Certificate certificate,
         X509Chain chain,
         SslPolicyErrors sslPolicyErrors)
      {
         return true;
      }


      public bool TestConnect(int iPort)
      {
         var bRetVal = Connect(iPort);
         Disconnect();
         return bRetVal;
      }
   }
}