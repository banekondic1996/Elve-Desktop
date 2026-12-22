const isLeapYear = (year) => {
    return (
      (year % 4 === 0 && year % 100 !== 0 && year % 400 !== 0) ||
      (year % 100 === 0 && year % 400 === 0)
    );
  };
  const getFebDays = (year) => {
    return isLeapYear(year) ? 29 : 28;
  };
  let calendar = document.querySelector('.calendar');
  let container = document.querySelector('.container');
  const month_names = [
    'January',
    'February',
    'March',
    'April',
    'May',
    'June',
    'July',
    'August',
    'September',
    'October',
    'November',
    'December',
  ];
  let month_picker = document.querySelector('#month-picker');
  const timeFormate = document.querySelector('.time-formate');
  const dateFormate = document.querySelector('.date-formate');
  const todayButton = document.querySelector('#today-button');
  const TASKBAR_THEME_STORAGE_KEY = 'elveTaskbarTheme';

  const normalizeHexColor = (color, fallback) => {
    if (typeof color !== 'string') return fallback;
    const trimmed = color.trim();
    if (/^#[0-9a-f]{6}$/i.test(trimmed)) return trimmed.toLowerCase();
    if (/^#[0-9a-f]{3}$/i.test(trimmed)) {
      return '#' + trimmed.slice(1).split('').map((part) => part + part).join('').toLowerCase();
    }
    return fallback;
  };

  const clamp = (value, min, max) => Math.min(Math.max(value, min), max);

  const hexToRgba = (hex, alpha) => {
    const normalized = normalizeHexColor(hex, '#000000');
    const safeAlpha = clamp(Number(alpha), 0, 1);
    const r = parseInt(normalized.slice(1, 3), 16);
    const g = parseInt(normalized.slice(3, 5), 16);
    const b = parseInt(normalized.slice(5, 7), 16);
    return `rgba(${r}, ${g}, ${b}, ${safeAlpha})`;
  };

  const loadTaskbarTheme = () => {
    try {
      return JSON.parse(localStorage.getItem(TASKBAR_THEME_STORAGE_KEY) || '{}');
    } catch (error) {
      return {};
    }
  };

  const applyElveTheme = (theme = {}) => {
    const surface = normalizeHexColor(theme.surfaceColor, '#050505');
    const accent = normalizeHexColor(theme.accentColor, '#b0b0b0');
    const baseAlpha = clamp(Number(theme.surfaceAlpha ?? 0.35), 0, 0.99);
    const panelAlpha = clamp(baseAlpha + 0.30, 0.68, 0.96);
    document.documentElement.style.setProperty('--bg-body', hexToRgba(surface, panelAlpha));
    document.documentElement.style.setProperty('--calendar-header', hexToRgba(surface, Math.min(panelAlpha + 0.04, 0.98)));
    document.documentElement.style.setProperty('--calendar-accent-soft', hexToRgba(accent, 0.28));
    document.documentElement.style.setProperty('--calendar-accent', accent);
  };

  window.applyElveTheme = applyElveTheme;
  applyElveTheme(loadTaskbarTheme());
  window.addEventListener('storage', (event) => {
    if (event.key === TASKBAR_THEME_STORAGE_KEY) {
      applyElveTheme(loadTaskbarTheme());
    }
  });
  
  month_picker.onclick = () => {
    month_list_container.classList.remove('hideonce');
    month_list_container.classList.remove('hide');
    month_list_container.classList.add('show');
    timeFormate.classList.remove('showtime');
    timeFormate.classList.add('hideTime');
    dateFormate.classList.remove('showtime');
    dateFormate.classList.add('hideTime');
  };
  
  const generateCalendar = (month, year) => {
    let calendar_days = document.querySelector('.calendar-days');
    calendar_days.innerHTML = '';
    let calendar_header_year = document.querySelector('#year');
    let days_of_month = [
      31,
      getFebDays(year),
      31,
      30,
      31,
      30,
      31,
      31,
      30,
      31,
      30,
      31,
    ];
    let currentDate = new Date();
    month_picker.innerHTML = month_names[month];
    calendar_header_year.innerHTML = year;
    let first_day = new Date(year, month);
for (let i = 0; i <= days_of_month[month] + first_day.getDay() - 1; i++) {
      let day = document.createElement('div');
      if (i >= first_day.getDay()) {
        day.innerHTML = i - first_day.getDay() + 1;
        if (i - first_day.getDay() + 1 === currentDate.getDate() &&
          year === currentDate.getFullYear() &&
          month === currentDate.getMonth()
        ) {
          day.classList.add('current-date');
        }
      }
      calendar_days.appendChild(day);
    }
  };
  //Month list creation
  let month_list = container.querySelector('.month-list');
  let month_list_container = container.querySelector('.month-list-container');
  month_names.forEach((e, index) => {
    let month = document.createElement('div');
    month.innerHTML = `<div>${e}</div>`;
    month_list.append(month);
    month.onclick = () => {
      currentMonth = index;
      generateCalendar(currentMonth, currentYear);
      month_list_container.classList.replace('show', 'hide');
      timeFormate.classList.remove('hideTime');
      timeFormate.classList.add('showtime');
      dateFormate.classList.remove('hideTime');
      dateFormate.classList.add('showtime');
    };
  });
  //Month list creation END

  //Hide month list
  (function () {month_list_container.classList.add('hideonce');})();
  //Hide month list END

  //Go through years
  document.querySelector('#pre-year').onclick = () => {
    currentYear--;
    generateCalendar(currentMonth, currentYear);
  };
  document.querySelector('#next-year').onclick = () => {
    currentYear++;
    generateCalendar(currentMonth, currentYear);
  };
  //Go through years END
  //Go through months
  document.querySelector('#pre-month').onclick = () => {
    console.log("prev month");
    if(currentMonth==0){currentMonth=12;currentYear--;}
    currentMonth--;
    
    generateCalendar(currentMonth, currentYear);
  };
  document.querySelector('#next-month').onclick = () => {
    console.log("next month");
    if(currentMonth==11){currentMonth=-1;currentYear++;}
    currentMonth++;
    generateCalendar(currentMonth, currentYear);
  };
  //Go through months END

  let currentDate = new Date();
  let currentMonth = currentDate.getMonth();
  let currentYear = currentDate.getFullYear();
  generateCalendar(currentMonth, currentYear);

  // ── Year picker (opens the same overlay as the month picker) ──────────────
  const yearListEl = document.createElement('div');
  yearListEl.className = 'month-list year-list';
  yearListEl.style.display = 'none';
  month_list_container.appendChild(yearListEl);
  let yearPageStart = currentYear - 5;
  const closeOverlay = () => {
    month_list_container.classList.replace('show', 'hide');
    timeFormate.classList.remove('hideTime');
    timeFormate.classList.add('showtime');
    dateFormate.classList.remove('hideTime');
    dateFormate.classList.add('showtime');
  };
  const renderYears = () => {
    yearListEl.innerHTML = '';
    const cell = (label, onclick, extraClass) => {
      const wrap = document.createElement('div');
      const inner = document.createElement('div');
      inner.textContent = label;
      if (extraClass) inner.className = extraClass;
      wrap.appendChild(inner);
      wrap.onclick = onclick;
      yearListEl.appendChild(wrap);
    };
    cell('‹', () => { yearPageStart -= 10; renderYears(); });
    for (let y = yearPageStart; y < yearPageStart + 10; y++) {
      cell(String(y), () => { currentYear = y; generateCalendar(currentMonth, currentYear); closeOverlay(); },
           y === currentYear ? 'current-year' : '');
    }
    cell('›', () => { yearPageStart += 10; renderYears(); });
  };
  yearListEl.addEventListener('wheel', (event) => {
    event.preventDefault();
    yearPageStart += event.deltaY > 0 ? 10 : -10;
    renderYears();
  }, { passive: false });
  const yearLabel = document.querySelector('#year');
  yearLabel.style.cursor = 'pointer';
  yearLabel.onclick = () => {
    yearPageStart = currentYear - 5;
    renderYears();
    month_list.style.display = 'none';
    yearListEl.style.display = 'flex';
    monthPickerOpen();
  };
  const monthPickerOpen = month_picker.onclick;
  month_picker.onclick = () => {
    month_list.style.display = '';
    yearListEl.style.display = 'none';
    monthPickerOpen();
  };

  // Every time the panel is opened: the picker overlay starts hidden, without the slide-away
  // animation, and the calendar shows today's month.
  // Clicking anywhere that is not a month/year cell closes the picker.
  month_list_container.addEventListener('click', (event) => {
    if (!month_list_container.classList.contains('show')) return;
    if (event.target.closest('.month-list > div, .year-list > div')) return;
    closeOverlay();
  });
  // This script runs against a shadow-DOM panel: `document` is the panel's host element, so a click
  // reaches it with the target retargeted to the host. Look at the real path instead.
  document.addEventListener('click', (event) => {
    if (!month_list_container.classList.contains('show')) return;
    const path = typeof event.composedPath === 'function' ? event.composedPath() : [event.target];
    const hit = (selector) => path.some(node => node && node.matches && node.matches(selector));
    if (hit('.month-list-container') || hit('#month-picker') || hit('#year')) return;
    closeOverlay();
  });

  window.onPanelShow = () => {
    month_list_container.classList.remove('show', 'hide');
    month_list_container.classList.add('hideonce');
    timeFormate.classList.remove('hideTime');
    timeFormate.classList.add('showtime');
    dateFormate.classList.remove('hideTime');
    dateFormate.classList.add('showtime');
    jumpToToday();
  };

  function jumpToToday() {
    const today = new Date();
    currentMonth = today.getMonth();
    currentYear = today.getFullYear();
    generateCalendar(currentMonth, currentYear);
  }

  if (todayButton) {
    todayButton.onclick = jumpToToday;
  }

  const todayShowTime = document.querySelector('.time-formate');
  const todayShowDate = document.querySelector('.date-formate');
  
  const currshowDate = new Date();
  const showCurrentDateOption = {
    year: 'numeric',
    month: 'long',
    day: 'numeric',
    weekday: 'long',
  };
  const currentDateFormate = new Intl.DateTimeFormat(
    'en-US',
    showCurrentDateOption
  ).format(currshowDate);
  todayShowDate.textContent = currentDateFormate;
  setInterval(() => {
    const timer = new Date();
    const option = {
      hour: 'numeric',
      minute: 'numeric',
      second: 'numeric',
    };
    const formateTimer = new Intl.DateTimeFormat('en-us', option).format(timer);
    let time = `${`${timer.getHours()}`.padStart(
      2,
      '0'
    )}:${`${timer.getMinutes()}`.padStart(
      2,
      '0'
    )}: ${`${timer.getSeconds()}`.padStart(2, '0')}`;
    todayShowTime.textContent = formateTimer;
  }, 1000);
  
