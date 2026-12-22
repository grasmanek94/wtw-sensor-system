import {
  fetchInitialData,
  pollDevices,
  setupChart,
  updateChartProperty,
  appendLiveData,
  setupTabs,
  updateDeviceTable,
  refreshIthoStatus,
  setIthoSpeed
} from './api.js';

window.setIthoSpeed = setIthoSpeed;

document.addEventListener('DOMContentLoaded', () => {
  setupTabs();
  let chartReady = false;
  const propertySelect = document.getElementById('property');
  propertySelect.addEventListener('change', () => {
    if (chartReady) updateChartProperty(propertySelect.value);
  });

  async function refresh() {
    const ithoRequest = refreshIthoStatus();
    if (!chartReady) {
      try {
        const { allData, now } = await fetchInitialData();
        await setupChart(allData, now, propertySelect.value);
        chartReady = true;
      } catch (error) {
        console.error('Could not load measurement history', error);
      }
    }

    try {
      const { devices, newData } = await pollDevices();
      updateDeviceTable(devices);
      if (chartReady) appendLiveData(newData);
    } catch (error) {
      console.error('Could not load device readings', error);
    }
    await ithoRequest;
    setTimeout(refresh, 5000);
  }

  refresh();
});
