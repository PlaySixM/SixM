// Process-local HTTPS responder for the launcher content test. It never forwards traffic.
using System;
using System.IO;
using System.Net;
using System.Net.Security;
using System.Net.Sockets;
using System.Security.Authentication;
using System.Security.Cryptography;
using System.Security.Cryptography.X509Certificates;
using System.Text;
using System.Threading;

public sealed class OnlineContentHttpsFixture : IDisposable {
    readonly TcpListener listener = new TcpListener(IPAddress.Loopback, 0);
    readonly IWebProxy previousProxy = WebRequest.DefaultWebProxy;
    readonly RemoteCertificateValidationCallback previousValidation = ServicePointManager.ServerCertificateValidationCallback;
    readonly RSA key = RSA.Create();
    readonly X509Certificate2 certificate;
    readonly Thread worker;
    volatile bool stopped;
    public int Requests;
    public volatile string Mode = "ok";
    public const string Body = "{\"title\":\"Current Session\"}";

    public OnlineContentHttpsFixture() {
        key.KeySize = 2048;
        var csr = new CertificateRequest("CN=sixm.win", key, HashAlgorithmName.SHA256, RSASignaturePadding.Pkcs1);
        using (var signed = csr.CreateSelfSigned(DateTimeOffset.UtcNow.AddHours(-1), DateTimeOffset.UtcNow.AddHours(1))) {
            // Windows SChannel requires the test TLS server certificate to have an associated key.
            certificate = new X509Certificate2(signed.Export(X509ContentType.Pfx), "", X509KeyStorageFlags.UserKeySet);
        }
        listener.Start();
        WebRequest.DefaultWebProxy = new WebProxy("http://127.0.0.1:" + ((IPEndPoint)listener.LocalEndpoint).Port);
        ServicePointManager.ServerCertificateValidationCallback = delegate(object sender, X509Certificate cert, X509Chain chain, SslPolicyErrors errors) {
            var request = sender as HttpWebRequest;
            return request != null && request.RequestUri.Host == "sixm.win" &&
                cert != null && cert.GetCertHashString() == certificate.Thumbprint;
        };
        worker = new Thread(Run);
        worker.IsBackground = true;
        worker.Start();
    }

    static string ReadHeaders(Stream stream) {
        var text = new StringBuilder();
        while (text.Length < 8192) {
            int value = stream.ReadByte();
            if (value < 0) break;
            text.Append((char)value);
            if (value == '\n' && text.ToString().EndsWith("\r\n\r\n", StringComparison.Ordinal)) return text.ToString();
        }
        throw new IOException("Invalid fixture request.");
    }
    static void Write(Stream stream, string text) {
        byte[] bytes = Encoding.ASCII.GetBytes(text);
        stream.Write(bytes, 0, bytes.Length);
        stream.Flush();
    }
    void Run() {
        while (!stopped) {
            try {
                using (TcpClient client = listener.AcceptTcpClient()) {
                    client.ReceiveTimeout = client.SendTimeout = 4000;
                    var tcp = client.GetStream();
                    if (!ReadHeaders(tcp).StartsWith("CONNECT sixm.win:443 ", StringComparison.OrdinalIgnoreCase)) continue;
                    Write(tcp, "HTTP/1.1 200 Connection Established\r\n\r\n");
                    using (var tls = new SslStream(tcp)) {
                        tls.AuthenticateAsServer(certificate, false, SslProtocols.Tls12, false);
                        var headers = ReadHeaders(tls);
                        Interlocked.Increment(ref Requests);
                        if (!headers.StartsWith("GET /test-content.json ", StringComparison.Ordinal)) continue;
                        string body = Mode == "wrong" ? new string('x', Body.Length) : Body;
                        if (Mode == "redirect") Write(tls, "HTTP/1.1 302 Found\r\nLocation: https://sixm.win/forbidden.json\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                        else Write(tls, "HTTP/1.1 200 OK\r\nContent-Length: " + body.Length + "\r\nConnection: close\r\n\r\n" + body);
                    }
                }
            } catch (SocketException) { }
              catch (IOException) { }
              catch (ObjectDisposedException) { }
              catch (AuthenticationException) { }
        }
    }
    public void Dispose() {
        WebRequest.DefaultWebProxy = previousProxy;
        ServicePointManager.ServerCertificateValidationCallback = previousValidation;
        stopped = true;
        listener.Stop();
        worker.Join();
        certificate.Dispose();
        key.Dispose();
    }
}
