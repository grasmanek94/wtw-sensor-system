/////////// API.js ///////////
function coordinatorUrl(endpoint) {
  return `coordinator.php?query=${encodeURIComponent(endpoint)}`;
}

const ITHO_FIELDS = [
  'fan_speed_percent', 'supply_rpm', 'exhaust_rpm', 'status', 'fault_code',
  'bypass_position', 'valve_position', 'mode', 'supply_temp_c', 'exhaust_temp_c'
];

const LOCATIONS = [0, 1, 2, 3, 4, 5];
const LOCATION_NAMES = {
  0: 'Living Room',
  1: 'Bathroom',
  2: 'Bedroom Front',
  3: 'Bedroom Left',
  4: 'Bedroom Right',
  5: 'Fresh Air Inlet'
};

const PROPERTY_LABELS = {
  temp_c: 'Temperature (°C)',
  co2_ppm: 'CO2 (PPM)',
  rh: 'Relative Humidity (%)',
  attainable_rh: 'Attainable RH (%)',
  rh_headroom: 'Relative Humidity (Headroom %)',
  state_at_this_time: 'Ventilation State'
};

const COLORS = ['#e6194b', '#3cb44b', '#ffe119', '#4363d8', '#f58231', '#911eb4'];

const highestSeq = {};
let chartData = {};
let timeOffset = 0;
let traceIndices = {};
let currentProperty = 'temp_c';

export async function fetchInitialData() {
  const { data: clock } = await axios.get(coordinatorUrl('/now'));
  const allData = {};

  for (const loc of LOCATIONS) {
    const [long, short, veryShort] = await Promise.all([
      fetchCSV(`/get/long?loc=${loc}`),
      fetchCSV(`/get/short?loc=${loc}`),
      fetchCSV(`/get/very_short?loc=${loc}`)
    ]);
    allData[loc] = [...long, ...short, ...veryShort];
    highestSeq[loc] = Math.max(0, ...allData[loc].map(d => Number(d.sequence_number)));
  }

  return { allData, now: Number(clock) };
}

export async function pollDevices() {
  const devices = await fetchCSV('/get/devices');
  const newData = {};
  for (const device of devices) {
    const loc = device.sensor_location_id;
    const seq = parseInt(device.sequence_number);
    if (seq > (highestSeq[loc] || 0)) {
      highestSeq[loc] = seq;
      newData[loc] = device;
    }
  }
  return { devices, newData };
}

async function fetchCSV(endpoint) {
  const { data, status } = await axios.get(coordinatorUrl(endpoint));
  return status === 204 ? [] : parseCSV(data);
}

function parseCSV(csv) {
  const lines = csv.trim().split('\n');
  const headers = lines[0].split(',').map(h => h.trim());
  return lines.slice(1).map(line => {
    const values = line.split(',').map(v => v.trim());
    return Object.fromEntries(headers.map((h, i) => [h, values[i]]));
  });
}

/////////// UI.js ///////////
export function setupTabs() {
  const buttons = document.querySelectorAll('.tab-button');
  const contents = document.querySelectorAll('.tab-content');
  buttons.forEach(button => {
    button.addEventListener('click', () => {
      const tab = button.getAttribute('data-tab');
      contents.forEach(content => content.classList.remove('active'));
      document.getElementById(tab).classList.add('active');
      const plot = document.getElementById('plot');
      if (tab === 'graph' && plot.data) {
        Plotly.Plots.resize(plot);
      }
    });
  });
}

export function updateDeviceTable(devices) {
  const tbody = document.querySelector('#deviceTable tbody');
  tbody.replaceChildren();
  devices.forEach(device => {
    const loc = device.sensor_location_id;
    const row = tbody.insertRow();
    row.insertCell().textContent = LOCATION_NAMES[loc] || loc;

    const mac = device.device_id ?? '';
    const macCell = row.insertCell();
    if (/^[0-9a-f]{12}$/i.test(mac)) {
      const configLink = document.createElement('a');
      configLink.href = `http://${mac}/config`;
      configLink.target = '_blank';
      configLink.rel = 'noopener';
      configLink.textContent = mac;
      macCell.appendChild(configLink);
    } else {
      macCell.textContent = mac;
    }

    const values = [
      device.sensor_status === '0' || device.sensor_status === '4608' ? 'OK' : 'Error',
      device.temp_c, device.co2_ppm, device.rh
    ];
    values.forEach(value => row.insertCell().textContent = value);

    const link = document.createElement('a');
    link.href = coordinatorUrl(`/get/devices?loc=${loc}`);
    link.target = '_blank';
    link.rel = 'noopener';
    link.textContent = 'Details';
    row.insertCell().appendChild(link);
  });
}

function showIthoStatus(linkStatus, values) {
  document.getElementById('ithoLinkStatus').textContent = linkStatus;
  const tbody = document.querySelector('#ithoStatus tbody');
  tbody.replaceChildren();
  const row = tbody.insertRow();
  ITHO_FIELDS.forEach((field, index) => {
    const value = values[index];
    row.insertCell().textContent = typeof value === 'number' && field.endsWith('_temp_c')
      ? value.toFixed(2)
      : (value ?? 'Unavailable');
  });
}

export async function refreshIthoStatus() {
  try {
    const { data } = await axios.get(coordinatorUrl('/itho/?format=json'));
    if (typeof data === 'string') {
      // Earlier combined coordinator firmware serves the same live values as HTML.
      const page = new DOMParser().parseFromString(data, 'text/html');
      const status = page.querySelector('dl dd');
      const cells = page.querySelectorAll('table[aria-label="Live HRU status"] tbody td');
      if (!status || cells.length !== ITHO_FIELDS.length) {
        throw new Error('Unrecognized HRU status response');
      }
      showIthoStatus(status.textContent.trim(), Array.from(cells, cell => cell.textContent.trim()));
    } else {
      showIthoStatus(data.i2c_status, ITHO_FIELDS.map(field => data[field]));
    }
  } catch (error) {
    console.error('Could not read HRU status', error);
    showIthoStatus('Could not read HRU status', []);
  }
}

export async function setIthoSpeed(level) {
  const message = document.getElementById('ithoCommand');
  const buttons = document.querySelectorAll('.speed-button');
  buttons.forEach(button => button.disabled = true);
  message.textContent = 'Sending speed command…';
  try {
    await axios.post(coordinatorUrl('/itho/speed'), { speed: level });
    message.textContent = 'Speed command acknowledged on I²C.';
  } catch (error) {
    console.error('Could not set HRU speed', error);
    message.textContent = 'Could not confirm the speed command.';
  } finally {
    buttons.forEach(button => button.disabled = false);
  }
  await refreshIthoStatus();
}

/////////// ChartManager.js (Plotly) ///////////
const layout = {
  title: '',
  xaxis: {
    type: 'date',
    fixedrange: false
  },
  yaxis: {
    title: '',
    automargin: true,
    fixedrange: true,
    autorange: true
  },
  legend: {
    orientation: 'h',
    x: 0.5,
    xanchor: 'center'
  },
  margin: { tp: 0, l: 0, r: 0, b: 0 },
  dragmode: 'pan'
};

function extractXY(data, property) {
  return data
    .map(d => {
      const x = new Date(timeOffset + parseInt(d.relative_time) * 1000);
      let y;
      if (property === 'rh_headroom') {
        const rh = parseFloat(d.rh);
        const attainable = parseFloat(d.attainable_rh);
        y = (!isNaN(rh) && !isNaN(attainable)) ? rh - attainable : NaN;
      } else {
        y = parseFloat(d[property]);
      }
      return (!isNaN(y) && isFinite(y)) ? { x, y } : null;
    })
    .filter(p => p !== null);
}

function buildTraces(property) {
  const data = [];
  traceIndices = {};
  LOCATIONS.forEach((loc, i) => {
    const points = extractXY(chartData[loc], property);
    if (points.length === 0) return;

    traceIndices[loc] = data.length;
    data.push({
      x: points.map(point => point.x),
      y: points.map(point => point.y),
      mode: 'lines',
      name: LOCATION_NAMES[loc],
      line: { color: COLORS[i % COLORS.length] }
    });
  });
  return data;
}

export async function setupChart(allData, deviceNow, property) {
  chartData = allData;
  currentProperty = property;
  timeOffset = Date.now() - deviceNow * 1000;
  layout.yaxis.title = PROPERTY_LABELS[property];

  const config = {
    responsive: true,
    scrollZoom: true,
    displayModeBar: true,
    displaylogo: false,
    doubleClick: 'reset',
    showTips: true
  };

  await Plotly.newPlot('plot', buildTraces(property), layout, config);
}

export function updateChartProperty(property) {
  currentProperty = property;
  layout.yaxis.title = PROPERTY_LABELS[property];
  Plotly.react('plot', buildTraces(property), layout);
}

export function appendLiveData(newData) {
  const update = { x: [], y: [] };
  const indices = [];
  let newTrace = false;

  Object.entries(newData).forEach(([loc, measurement]) => {
    if (!chartData[loc]) return;
    chartData[loc].push(measurement);
    const [point] = extractXY([measurement], currentProperty);
    if (!point) return;

    const index = traceIndices[loc];
    if (index === undefined) {
      newTrace = true;
      return;
    }
    update.x.push([point.x]);
    update.y.push([point.y]);
    indices.push(index);
  });

  if (newTrace) {
    updateChartProperty(currentProperty);
  } else if (indices.length > 0) {
    Plotly.extendTraces('plot', update, indices);
  }
}
