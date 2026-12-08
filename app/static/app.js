let historyChart = null;
let selectedPeriod = "24h";
let historyRefreshBusy = false;

const $ = id => document.getElementById(id);

function formatNumber(value, digits = 1) {
  if (value === null || value === undefined || value === "") return "—";
  const number = Number(value);
  return Number.isFinite(number) ? number.toFixed(digits) : "—";
}

function qualityClass(value) {
  if (value === "Bardzo dobra" || value === "Dobra") return "good";
  if (value === "Srednia" || value === "Średnia") return "medium";
  if (value) return "bad";
  return "";
}

function updateDate() {
  $("todayDate").textContent = new Date().toLocaleDateString("pl-PL", {
    weekday: "long", day: "numeric", month: "long", year: "numeric"
  });
}

async function refreshCurrent() {
  const connection = $("connection");
  try {
    const response = await fetch("/api/current", { cache: "no-store" });
    if (!response.ok) throw new Error("Błąd serwera");
    const data = await response.json();

    if (!data.online) throw new Error(data.error || "ESP32 niedostępne");

    $("temp").textContent = formatNumber(data.temperature);
    $("hum").textContent = formatNumber(data.humidity);
    $("quality").textContent = data.quality || "Brak danych";
    $("quality").className = "metric-value quality-value " + qualityClass(data.quality);
    $("voc").textContent = formatNumber(data.voc, 0);
    $("alarmBanner").style.display = data.alarm ? "flex" : "none";

    $("tempStatus").textContent = data.alarm ? "Powyżej progu 28°C" : "Wartość aktualna";
    connection.classList.remove("offline");
    connection.innerHTML = "<i></i><span>ESP32 ONLINE</span>";
    $("sideDot").classList.remove("offline");
    $("sideStatus").textContent = "Połączono · odczyt aktywny";
    $("lastUpdate").textContent = "Ostatni odczyt: " + new Date().toLocaleTimeString("pl-PL");
  } catch (error) {
    connection.classList.add("offline");
    connection.innerHTML = "<i></i><span>Brak połączenia</span>";
    $("sideDot").classList.add("offline");
    $("sideStatus").textContent = "Urządzenie offline";
    $("lastUpdate").textContent = "Nie można pobrać danych";
  }
}

function renderChart(rows) {
  const empty = $("chartEmpty");
  empty.style.display = rows.length ? "none" : "grid";

  const labels = rows.map(row => {
    const date = new Date(row.timestamp * 1000);
    return date.toLocaleString("pl-PL", {
      day: "2-digit", month: "2-digit", hour: "2-digit", minute: "2-digit"
    });
  });

  if (historyChart) historyChart.destroy();

  historyChart = new Chart($("historyChart"), {
    type: "line",
    data: {
      labels,
      datasets: [
        {
          label: "Temperatura (°C)",
          data: rows.map(row => row.temperature),
          borderColor: "#4385f5",
          backgroundColor: "rgba(67,133,245,.10)",
          pointRadius: rows.length > 100 ? 0 : 2,
          pointHoverRadius: 4,
          borderWidth: 2,
          tension: .32,
          spanGaps: true,
          yAxisID: "y"
        },
        {
          label: "Wilgotność (%)",
          data: rows.map(row => row.humidity),
          borderColor: "#19bd91",
          backgroundColor: "rgba(25,189,145,.08)",
          pointRadius: rows.length > 100 ? 0 : 2,
          pointHoverRadius: 4,
          borderWidth: 2,
          tension: .32,
          spanGaps: true,
          yAxisID: "y1"
        }
      ]
    },
    options: {
      responsive: true,
      maintainAspectRatio: false,
      interaction: { mode: "index", intersect: false },
      plugins: {
        legend: { display: false },
        tooltip: { backgroundColor: "#17243a", padding: 11, titleFont: { family: "DM Sans" }, bodyFont: { family: "DM Sans" } }
      },
      scales: {
        x: {
          grid: { display: false },
          ticks: { color: "#9aa6b5", maxTicksLimit: 8, maxRotation: 0, font: { size: 9 } },
          border: { display: false }
        },
        y: {
          position: "left",
          grid: { color: "#eef2f7" },
          ticks: { color: "#4385f5", font: { size: 9 } },
          border: { display: false },
          title: { display: true, text: "°C", color: "#4385f5", font: { size: 10 } }
        },
        y1: {
          position: "right",
          grid: { drawOnChartArea: false },
          ticks: { color: "#19bd91", font: { size: 9 } },
          border: { display: false },
          title: { display: true, text: "%", color: "#19bd91", font: { size: 10 } }
        }
      }
    }
  });
}

function renderTable(rows) {
  const latest = rows.slice(-12).reverse();
  $("tableCount").textContent = `${rows.length} ${rows.length === 1 ? "wpis" : "wpisów"}`;

  if (!latest.length) {
    $("historyBody").innerHTML = '<tr><td colspan="6" class="empty-row">Brak pomiarów w wybranym okresie.</td></tr>';
    return;
  }

  $("historyBody").innerHTML = latest.map(row => {
    const qClass = qualityClass(row.quality);
    return `<tr>
      <td>${row.time}</td>
      <td><strong>${formatNumber(row.temperature)} °C</strong></td>
      <td>${formatNumber(row.humidity)} %</td>
      <td><span class="quality-chip ${qClass}">${row.quality || "—"}</span></td>
      <td>${formatNumber(row.voc, 0)}</td>
      <td><span class="status-chip ${row.alarm ? "alarm" : ""}">${row.alarm ? "ALARM" : "OK"}</span></td>
    </tr>`;
  }).join("");
}

async function refreshHistory() {
  if (historyRefreshBusy) return;
  historyRefreshBusy = true;
  try {
    const response = await fetch(`/api/history?period=${encodeURIComponent(selectedPeriod)}`, { cache: "no-store" });
    if (!response.ok) throw new Error("Nie udało się pobrać historii");
    const rows = await response.json();

    $("recordCount").textContent = `${rows.length.toLocaleString("pl-PL")} zapisanych pomiarów`;
    $("exportButton").href = `/export/csv?period=${encodeURIComponent(selectedPeriod)}`;
    renderChart(rows);
    renderTable(rows);
  } catch (error) {
    $("recordCount").textContent = "Błąd pobierania historii";
    $("historyBody").innerHTML = '<tr><td colspan="6" class="empty-row">Nie udało się pobrać historii.</td></tr>';
  } finally {
    historyRefreshBusy = false;
  }
}

$("periods").addEventListener("click", event => {
  const button = event.target.closest("button[data-period]");
  if (!button) return;
  selectedPeriod = button.dataset.period;
  document.querySelectorAll("#periods button").forEach(item => {
    item.classList.toggle("selected", item === button);
  });
  refreshHistory();
});

updateDate();
refreshCurrent();
refreshHistory();
setInterval(refreshCurrent, 2000);
setInterval(refreshHistory, 15000);
