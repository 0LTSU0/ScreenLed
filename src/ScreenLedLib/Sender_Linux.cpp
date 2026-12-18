#include <Sender_Linux.h>
#include "Log.h"

void Sender::updateConfig(ScreenCapConfig conf)
{
	std::lock_guard lock(m_confMutex);
	m_conf = conf;
}

void Sender::run()
{
	m_running = true;
    if (!initSender())
    {
        LIB_ERROR() << "Could not initialize sender";
        return;
    }
	
	while (m_running)
	{
        rgbAnalysisResult rgbData;
        rgbAnalysisResult rgbDataVideo;
        rgbAnalysisResult rgbDataAudio;
        switch (m_sendingSource)
        {
        case SendSource::VIDEO:
            rgbData = m_rgbDataMailbox->get();
            m_prevFrameSendSource = SendSource::VIDEO;
            break;
        case SendSource::AUDIO:
            rgbData = m_AudioRgbDataMailbox->get();
            m_prevFrameSendSource = SendSource::AUDIO;
            break;
        case SendSource::AUTO:
            rgbDataVideo = m_rgbDataMailbox->get();
            rgbDataAudio = m_AudioRgbDataMailbox->get();
            if (std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - rgbDataVideo.last_change_ts).count() > 5000)
            {
                rgbData = rgbDataAudio;
                if (m_prevFrameSendSource == SendSource::VIDEO)
                {
                    LIB_DEBUG() << "Screen content not updated in last 5s, sending audio results instead";
                }
                m_prevFrameSendSource = SendSource::AUDIO;
            } else {
                rgbData = rgbDataVideo;
                if (m_prevFrameSendSource == SendSource::AUDIO)
                {
                    LIB_DEBUG() << "Screen content updated, sending video results";
                }
                m_prevFrameSendSource = SendSource::VIDEO;
            }
            break;
        default:
            break;
        }

        sendRgbData(rgbData);
	}
}

void Sender::stop()
{
	m_running = false;
}

bool Sender::initSender()
{
    std::lock_guard lock(m_confMutex);
    for (const auto& client : m_conf.c_clientInfos) 
    {
        LIB_DEBUG() << "Opening UDP Port (Linux)";
        // Create UDP socket 
        int sock = ::socket(AF_INET, SOCK_DGRAM, 0); 
        if (sock < 0) 
        { 
            LIB_ERROR() << "Socket creation failed:" << strerror(errno);
            return false; 
        }
        sockaddr_in addr{}; 
        addr.sin_family = AF_INET; 
        addr.sin_port = htons(client.port);

        // Convert IP address from string to binary form 
        if (inet_pton(AF_INET, client.host.c_str(), &addr.sin_addr) != 1) 
        { 
            LIB_ERROR() << "Invalid IP address:" << QString::fromStdString(client.host);
            ::close(sock); 
            return false; 
        }
        m_clientSocks.push_back({ sock, addr });

        m_socksOpen = !m_clientSocks.empty(); 
    }
    return m_socksOpen;
}

void Sender::deinitSender() 
{ 
    if (m_socksOpen) 
    { 
        for (const auto& c : m_clientSocks) 
        { 
            LIB_DEBUG() << "Closing UDP Port (Linux): " << c.sock;
            ::close(c.sock); 
        } 
    } 
    m_socksOpen = false; 
    m_clientSocks.clear(); 
}

const std::string Sender::createRGBDataString(std::vector<rgbValue>& data) {
    std::string packet = "";
    for (const auto& val : data) {
        packet.append(std::format("{},{},{};", val.r, val.g, val.b));
    }
    return packet;
}

void Sender::sendRgbData(rgbAnalysisResult& data)
{
    const std::string packet = createRGBDataString(data.rgb_values);
    const char* buf = packet.c_str();
    const int len = static_cast<int>(packet.size());

    for (const auto& c : m_clientSocks) {
        const ssize_t res = sendto(
            c.sock,
            buf,
            packet.size(),
            0,
            reinterpret_cast<const sockaddr*>(&c.addr),
            sizeof(c.addr)
        );

        if (res == -1) {
            LIB_ERROR() << "sendto failed:" << strerror(errno);
        }
    }

    auto delay = std::chrono::steady_clock::now() - data.source_ss_timestamp;

    std::lock_guard<std::mutex> lock(m_ss_to_send_times_mutex);

    m_ss_to_send_times[m_sent_frames % size] =
        std::chrono::duration_cast<std::chrono::milliseconds>(delay);
}

std::chrono::milliseconds Sender::getSSToSentDelay()
{
    std::lock_guard<std::mutex> lock(m_ss_to_send_times_mutex);

    std::chrono::milliseconds total{ 0 };
    for (const auto& value : m_ss_to_send_times)
    {
        total += value;
    }
    return total / m_ss_to_send_times.size();
}

void Sender::setSendSource(SendSource src)
{
    m_sendingSource = src;
}
