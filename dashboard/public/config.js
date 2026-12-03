// Cấu hình dashboard — sửa cho khớp broker/backend của nhóm.
window.FEEDER_CONFIG = {
  // Broker công cộng qua WebSocket bảo mật (trình duyệt không dùng được TCP 1883)
  BROKER_WS: "wss://broker.hivemq.com:8884/mqtt",
  GROUP: "N07",
  DEVICE: "01",
  // Backend TH4 (SQLite). Mở dashboard từ backend thì dùng chính origin đó.
  API: location.protocol.startsWith("http") ? location.origin : "http://localhost:8000",
};
